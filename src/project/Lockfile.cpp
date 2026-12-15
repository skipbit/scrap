#include "project/Lockfile.h"

#include "digest/DigestText.h"
#include "file/WholeFile.h"
#include "project/DependencyGraph.h"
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
constexpr std::array<std::string_view, 6> KnownLockedKeys{ "name", "git", "commit", "url", "hash", "path" };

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

    const auto pair = [&](const std::string_view source, const std::string_view fixedBy) -> std::expected<std::pair<std::string, std::string>, ManifestError> {
        auto where = requireString(file, table, "dependency", source);
        if (! where.has_value()) {
            return std::unexpected(where.error());
        }
        auto fixed = requireString(file, table, "dependency", fixedBy);
        if (! fixed.has_value()) {
            return std::unexpected(fixed.error());
        }
        return std::pair{ std::move(where->value), std::move(fixed->value) };
    };
    if (table.contains("git")) {
        auto git = pair("git", "commit");
        if (! git.has_value()) {
            return std::unexpected(git.error());
        }
        locked.source = LockedGit{ .repository = std::move(git->first), .commit = std::move(git->second) };
        return locked;
    }
    if (table.contains("url")) {
        auto url = pair("url", "hash");
        if (! url.has_value()) {
            return std::unexpected(url.error());
        }
        if (! Digest::isSha256Digest(url->second)) {
            return std::unexpected(errorAt(file, *table.get("hash"), "dependency.hash", "must be sha256: followed by 64 lowercase hexadecimal digits"));
        }
        locked.source = LockedUrl{ .url = std::move(url->first), .hash = std::move(url->second) };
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
        table.insert("git", git->repository);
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

Lockfile lockfileOf(const DependencyGraph& graph)
{
    Lockfile lockfile;
    for (const ResolvedDependency& dependency : graph.dependencies) {
        if (dependency.partOf.has_value()) {
            continue;
        }
        if (dependency.fetched.has_value()) {
            lockfile.dependencies.push_back(LockedDependency{ .name = dependency.name, .source = LockedUrl{ .url = dependency.fetched->url, .hash = Digest::sha256Digest(dependency.fetched->sha256) } });
        } else {
            lockfile.dependencies.push_back(LockedDependency{ .name = dependency.name, .source = LockedPath{ .path = dependency.root } });
        }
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
