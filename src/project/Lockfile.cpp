#include "project/Lockfile.h"

#include "digest/DigestText.h"
#include "file/WholeFile.h"
#include "project/DependencyGraph.h"
#include "project/DependencyParser.h"
#include "project/ManifestError.h"
#include "project/ManifestFields.h"
#include "toolchain/driver/TomlText.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Project {

namespace {

/// Top-level keys of the lockfile.
constexpr std::array<std::string_view, 2> KnownLockfileKeys{ "version", "dependency" };

/// Keys that name where a dependency of the lockfile comes from, of which it takes one.
constexpr std::array<std::string_view, 3> LockedSourceKeys{ "git", "url", "path" };

/// Keys of one dependency of the lockfile.
constexpr std::array<std::string_view, 9> KnownLockedKeys{ "name", "git", "tag", "branch", "rev", "commit", "url", "hash", "path" };

/**
 * Reject a version of the lockfile other than LockfileVersion, with the
 * advice to update scrap.
 */
std::expected<void, ManifestError> checkVersion(const std::filesystem::path& file, const toml::table& root)
{
    const toml::node* node = root.get("version");
    if (node == nullptr) {
        return std::unexpected(errorWithoutPosition(file, "version", "required key is missing"));
    }
    const auto version = node->value<std::int64_t>();
    if (! version.has_value()) {
        return std::unexpected(errorAt(file, *node, "version", "must be an integer"));
    }
    if (*version != LockfileVersion) {
        return std::unexpected(errorAt(file, *node, "version", "is format " + std::to_string(*version) + ", which this version of scrap does not read; update scrap"));
    }
    return {};
}

/**
 * Read where one dependency of the lockfile comes from: the git repository
 * and its commit, the URL and its hash, or the path.
 */
std::expected<LockedDependency, ManifestError> parseLocked(const std::filesystem::path& file, const toml::table& table)
{
    if (auto known = rejectUnknownKeys(file, table, "dependency", KnownLockedKeys); ! known.has_value()) {
        return std::unexpected(known.error());
    }
    auto name = requireString(file, table, "dependency", "name");
    if (! name.has_value()) {
        return std::unexpected(name.error());
    }
    const auto sources = std::ranges::count_if(LockedSourceKeys, [&](const std::string_view key) {
        return table.contains(key);
    });
    if (sources != 1) {
        return std::unexpected(errorAt(file, table, "dependency", "must name one of git, url or path"));
    }
    LockedDependency locked{ .name = std::move(name->value), .source = LockedPath{} };

    if (table.contains("git")) {
        auto source = parseGitSource(file, table, "dependency");
        if (! source.has_value()) {
            return std::unexpected(source.error());
        }
        auto commit = requireString(file, table, "dependency", "commit");
        if (! commit.has_value()) {
            return std::unexpected(commit.error());
        }
        if (! Digest::isCommitId(commit->value)) {
            return std::unexpected(errorAt(file, *commit->node, "dependency.commit", "must be 40 or 64 lowercase hexadecimal digits"));
        }
        locked.source = LockedGit{ .source = std::move(*source), .commit = std::move(commit->value) };
        return locked;
    }
    if (table.contains("url")) {
        auto url = requireString(file, table, "dependency", "url");
        if (! url.has_value()) {
            return std::unexpected(url.error());
        }
        auto hash = requireString(file, table, "dependency", "hash");
        if (! hash.has_value()) {
            return std::unexpected(hash.error());
        }
        if (! Digest::isSha256Digest(hash->value)) {
            return std::unexpected(errorAt(file, *hash->node, "dependency.hash", "must be sha256: followed by 64 lowercase hexadecimal digits"));
        }
        locked.source = LockedUrl{ .url = std::move(url->value), .hash = std::move(hash->value) };
        return locked;
    }
    auto path = requireString(file, table, "dependency", "path");
    if (! path.has_value()) {
        return std::unexpected(path.error());
    }
    locked.source = LockedPath{ .path = std::filesystem::path{ path->value } };
    return locked;
}

/**
 * Read the dependencies of the lockfile, if it lists any.
 */
std::expected<std::vector<LockedDependency>, ManifestError> parseLockedDependencies(const std::filesystem::path& file, const toml::table& root)
{
    const toml::node* node = root.get("dependency");
    if (node == nullptr) {
        return std::vector<LockedDependency>{};
    }
    const toml::array* entries = node->as_array();
    if (entries == nullptr) {
        return std::unexpected(errorAt(file, *node, "dependency", "must be an array of tables"));
    }
    std::vector<LockedDependency> dependencies;
    dependencies.reserve(entries->size());
    for (const toml::node& entry : *entries) {
        const toml::table* table = entry.as_table();
        if (table == nullptr) {
            return std::unexpected(errorAt(file, entry, "dependency", "must be an array of tables"));
        }
        auto locked = parseLocked(file, *table);
        if (! locked.has_value()) {
            return std::unexpected(locked.error());
        }
        dependencies.push_back(std::move(*locked));
    }
    return dependencies;
}

/**
 * The table one dependency is written as.
 */
toml::table tableOf(const LockedDependency& dependency)
{
    toml::table table{ { "name", dependency.name } };
    if (const auto* git = std::get_if<LockedGit>(&dependency.source); git != nullptr) {
        table.insert("git", git->source.repository);
        if (const auto key = gitPointKeyOf(git->source.point); key.has_value()) {
            table.insert(*key, git->source.pointName);
        }
        table.insert("commit", git->commit);
    } else if (const auto* url = std::get_if<LockedUrl>(&dependency.source); url != nullptr) {
        table.insert("url", url->url);
        table.insert("hash", url->hash);
    } else {
        table.insert("path", std::get<LockedPath>(dependency.source).path.generic_string());
    }
    return table;
}

}  // anonymous namespace

std::expected<Lockfile, ManifestError> parseLockfile(const std::string_view text, const std::filesystem::path& file)
{
    const toml::parse_result parsed = toml::parse(text);
    if (! parsed) {
        const toml::parse_error& error = parsed.error();
        return std::unexpected(ManifestError{ .file = file, .position = toPosition(error.source().begin), .key = {}, .message = std::string{ error.description() }, .kind = ManifestErrorKind::Invalid });
    }
    if (auto version = checkVersion(file, parsed.table()); ! version.has_value()) {
        return std::unexpected(version.error());
    }
    if (auto known = rejectUnknownKeys(file, parsed.table(), {}, KnownLockfileKeys); ! known.has_value()) {
        return std::unexpected(known.error());
    }
    auto dependencies = parseLockedDependencies(file, parsed.table());
    if (! dependencies.has_value()) {
        return std::unexpected(dependencies.error());
    }
    return Lockfile{ .dependencies = std::move(*dependencies) };
}

std::optional<std::string> lockedSha256Of(const Lockfile& lockfile, const std::string_view name, const std::string_view url)
{
    const auto locked = std::ranges::find(lockfile.dependencies, name, &LockedDependency::name);
    if (locked == lockfile.dependencies.end()) {
        return std::nullopt;
    }
    const auto* archive = std::get_if<LockedUrl>(&locked->source);
    if (archive == nullptr || archive->url != url) {
        return std::nullopt;
    }
    return Digest::sha256HexOf(archive->hash);
}

std::optional<std::string> lockedCommitOf(const Lockfile& lockfile, const std::string_view name, const GitSource& source)
{
    const auto locked = std::ranges::find(lockfile.dependencies, name, &LockedDependency::name);
    if (locked == lockfile.dependencies.end()) {
        return std::nullopt;
    }
    const auto* git = std::get_if<LockedGit>(&locked->source);
    if (git == nullptr || git->source != source) {
        return std::nullopt;
    }
    return git->commit;
}

Lockfile withoutCommits(Lockfile lockfile)
{
    std::erase_if(lockfile.dependencies, [](const LockedDependency& dependency) {
        return std::holds_alternative<LockedGit>(dependency.source);
    });
    return lockfile;
}

Lockfile withoutCommitsOf(Lockfile lockfile, const std::vector<std::string>& names)
{
    std::erase_if(lockfile.dependencies, [&names](const LockedDependency& dependency) {
        return std::holds_alternative<LockedGit>(dependency.source) && std::ranges::contains(names, dependency.name);
    });
    return lockfile;
}

Lockfile lockfileOf(const DependencyGraph& graph)
{
    Lockfile lockfile;
    for (const ResolvedDependency& dependency : graph.dependencies) {
        if (dependency.partOf.has_value()) {
            continue;
        }
        LockedDependency locked{ .name = dependency.name, .source = LockedPath{ .path = dependency.root } };
        if (dependency.fetched.has_value()) {
            if (const auto* git = std::get_if<FetchedCommit>(&*dependency.fetched); git != nullptr) {
                locked.source = LockedGit{ .source = git->source, .commit = git->commit };
            } else {
                const auto& archive = std::get<FetchedArchive>(*dependency.fetched);
                locked.source = LockedUrl{ .url = archive.url, .hash = Digest::sha256Digest(archive.sha256) };
            }
        }
        lockfile.dependencies.push_back(std::move(locked));
    }
    std::ranges::sort(lockfile.dependencies, {}, &LockedDependency::name);
    return lockfile;
}

std::string renderLockfile(const Lockfile& lockfile)
{
    toml::table root{ { "version", LockfileVersion } };
    if (! lockfile.dependencies.empty()) {
        toml::array dependencies;
        for (const LockedDependency& dependency : lockfile.dependencies) {
            dependencies.push_back(tableOf(dependency));
        }
        root.insert("dependency", std::move(dependencies));
    }
    return Toolchain::tomlText(root);
}

std::expected<std::optional<Lockfile>, ManifestError> loadLockfile(const std::filesystem::path& projectRoot)
{
    const std::filesystem::path file = projectRoot / LockfileName;
    std::error_code ec;
    if (! std::filesystem::exists(file, ec) && ! ec) {
        return std::nullopt;
    }
    const auto text = File::readWholeFile(file);
    if (! text.has_value()) {
        return std::unexpected(ManifestError{ .file = file, .position = std::nullopt, .key = {}, .message = "cannot read the lockfile", .kind = ManifestErrorKind::Unreadable });
    }
    return parseLockfile(*text, file);
}

std::error_code storeLockfile(const std::filesystem::path& projectRoot, const Lockfile& lockfile)
{
    const std::filesystem::path file = projectRoot / LockfileName;
    std::error_code ec;
    if (lockfile.dependencies.empty()) {
        std::filesystem::remove(file, ec);
        return ec;
    }
    const std::string text = renderLockfile(lockfile);
    if (const auto current = File::readWholeFile(file); current.has_value() && (*current == text)) {
        return {};
    }
    return File::replaceFile(file, text);
}

}  // namespace scrap::Project
