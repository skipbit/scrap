#include "project/DependencyParser.h"

#include "digest/DigestText.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"
#include "project/ManifestFields.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Project {

namespace {

/// Keys one entry of [dependencies] takes.
constexpr std::array<std::string_view, 12> KnownDependencyKeys{ "git", "tag", "branch", "rev", "url", "sha256", "path", "public", "build", "libs", "cmake-args", "lib" };

/// Keys of an entry that a later version reads.
constexpr std::array<std::string_view, 2> LaterDependencyKeys{ "version", "features" };

/// Keys that name where a dependency comes from, of which an entry takes one.
constexpr std::array<std::string_view, 3> SourceKeys{ "git", "url", "path" };

/// Keys that name the commit a git dependency uses, of which it takes one at most.
constexpr std::array<std::string_view, 3> GitPointKeys{ "tag", "branch", "rev" };

/// Keys the lib table of an entry takes: those of [[lib]] but name.
constexpr std::array<std::string_view, 7> KnownDefinitionKeys{ "src", "include-dirs", "defines", "compile-flags", "c-compile-flags", "cpp-compile-flags", "public" };

/// What the paths of a definition are relative to, as a message names it.
constexpr std::string_view DependencyRoot = "the root of the dependency";

/// The way to build that build names.
constexpr std::string_view CmakeBuild = "cmake";

/**
 * @p keys joined by @p separator.
 */
std::string joined(const std::span<const std::string_view> keys, const std::string_view separator)
{
    std::string text;
    for (const std::string_view key : keys) {
        if (! text.empty()) {
            text += separator;
        }
        text += key;
    }
    return text;
}

/**
 * Reject a key of @p table that a later version reads, with the keys this
 * one takes.
 */
std::expected<void, ManifestError> rejectLaterKeys(const std::filesystem::path& file, const toml::table& table, const std::string_view prefix)
{
    for (const std::string_view key : LaterDependencyKeys) {
        if (const toml::node* node = table.get(key); node != nullptr) {
            return std::unexpected(errorAt(file, *node, dotted(prefix, key), "is not read by this version of scrap; update scrap to use it, or write one of " + joined(KnownDependencyKeys, " ")));
        }
    }
    return {};
}

/**
 * The key among @p keys that @p table has, or nothing; a second one is
 * reported, as the entry takes one at most.
 */
std::expected<std::optional<std::string_view>, ManifestError> theOneOf(const std::filesystem::path& file,
                                                                       const toml::table& table,
                                                                       const std::string_view prefix,
                                                                       const std::span<const std::string_view> keys)
{
    std::optional<std::string_view> found;
    for (const std::string_view key : keys) {
        const toml::node* node = table.get(key);
        if (node == nullptr) {
            continue;
        }
        if (found.has_value()) {
            return std::unexpected(errorAt(file, *node, dotted(prefix, key), "is written with " + std::string{ *found } + "; write one of " + joined(keys, ", ")));
        }
        found = key;
    }
    return found;
}

/**
 * Reject each of @p keys in @p table, as the source of the entry, @p source,
 * does not take them.
 */
std::expected<void, ManifestError> rejectKeysOfOtherSources(const std::filesystem::path& file,
                                                            const toml::table& table,
                                                            const std::string_view prefix,
                                                            const std::span<const std::string_view> keys,
                                                            const std::string_view source)
{
    for (const std::string_view key : keys) {
        if (const toml::node* node = table.get(key); node != nullptr) {
            return std::unexpected(errorAt(file, *node, dotted(prefix, key), "is taken only by a dependency written with " + std::string{ source }));
        }
    }
    return {};
}

/**
 * The kind of point @p key, one of GitPointKeys, names.
 */
GitPointKind pointKindOf(const std::string_view key)
{
    if (key == "tag") {
        return GitPointKind::Tag;
    }
    if (key == "branch") {
        return GitPointKind::Branch;
    }
    return GitPointKind::Commit;
}

/**
 * Whether git would take @p repository for a directory relative to where it
 * runs: what is neither a URL, nor host:path, nor an absolute path.
 */
bool isRelativeRepository(const std::string_view repository)
{
    const std::size_t slash = repository.find('/');
    return (slash != 0) && ! repository.substr(0, slash).contains(':');
}

/**
 * @p text with its ASCII capitals in lower case.
 */
std::string lowercased(std::string text)
{
    std::ranges::transform(text, text.begin(), [](const char ch) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    });
    return text;
}

/**
 * Read the SHA-256 of a URL dependency, in lower case.
 */
std::expected<std::string, ManifestError> parseSha256(const std::filesystem::path& file, const toml::node& node, const std::string_view prefix)
{
    auto field = readString(file, node, dotted(prefix, "sha256"));
    if (! field.has_value()) {
        return std::unexpected(field.error());
    }
    std::string sha256 = lowercased(std::move(field->value));
    if (! Digest::isSha256Hex(sha256)) {
        return std::unexpected(errorAt(file, node, dotted(prefix, "sha256"), "must be 64 hexadecimal digits"));
    }
    return sha256;
}

/**
 * Read a URL dependency: the archive, and its SHA-256 if the entry states it.
 */
std::expected<UrlSource, ManifestError> parseUrl(const std::filesystem::path& file, const toml::table& table, const std::string_view prefix)
{
    auto url = requireString(file, table, prefix, "url");
    if (! url.has_value()) {
        return std::unexpected(url.error());
    }
    UrlSource source{ .url = std::move(url->value), .sha256 = std::nullopt };
    if (const toml::node* node = table.get("sha256"); node != nullptr) {
        auto sha256 = parseSha256(file, *node, prefix);
        if (! sha256.has_value()) {
            return std::unexpected(sha256.error());
        }
        source.sha256 = std::move(*sha256);
    }
    return source;
}

/**
 * Read where the dependency in @p table comes from: the one of git, url and
 * path it names, with the keys that source takes. A key of another source is
 * reported.
 */
std::expected<DependencySource, ManifestError> parseSource(const std::filesystem::path& file, const toml::table& table, const std::string_view prefix)
{
    auto named = theOneOf(file, table, prefix, SourceKeys);
    if (! named.has_value()) {
        return std::unexpected(named.error());
    }
    const std::optional<std::string_view> key = *named;
    if (! key.has_value()) {
        return std::unexpected(errorAt(file, table, std::string{ prefix }, "names no source; write one of " + joined(SourceKeys, ", ")));
    }
    const std::string_view source = *key;
    if (source != "git") {
        if (auto other = rejectKeysOfOtherSources(file, table, prefix, GitPointKeys, "git"); ! other.has_value()) {
            return std::unexpected(other.error());
        }
    }
    if (source != "url") {
        constexpr std::array<std::string_view, 1> UrlKeys{ "sha256" };
        if (auto other = rejectKeysOfOtherSources(file, table, prefix, UrlKeys, "url"); ! other.has_value()) {
            return std::unexpected(other.error());
        }
    }

    if (source == "git") {
        auto git = parseGitSource(file, table, prefix);
        if (! git.has_value()) {
            return std::unexpected(git.error());
        }
        if (isRelativeRepository(git->repository)) {
            return std::unexpected(errorAt(file, *table.get("git"), dotted(prefix, "git"), "must be the URL of a repository; write a directory of this machine with path"));
        }
        return DependencySource{ std::move(*git) };
    }
    if (source == "url") {
        return parseUrl(file, table, prefix).transform([](UrlSource url) {
            return DependencySource{ std::move(url) };
        });
    }
    auto path = requireString(file, table, prefix, "path");
    if (! path.has_value()) {
        return std::unexpected(path.error());
    }
    return DependencySource{ PathSource{ .path = std::filesystem::path{ path->value } } };
}

/**
 * Read the library a dependency is built as, from its lib table, if it has
 * one. The sources are listed, each relative to the root of the dependency.
 */
std::expected<std::optional<LibraryDefinition>, ManifestError> parseDefinition(const std::filesystem::path& file,
                                                                               const toml::table& entry,
                                                                               const std::string_view prefix)
{
    const toml::node* node = entry.get("lib");
    if (node == nullptr) {
        return std::nullopt;
    }
    const std::string key = dotted(prefix, "lib");
    const toml::table* table = node->as_table();
    if (table == nullptr) {
        return std::unexpected(errorAt(file, *node, key, "must be a table"));
    }
    if (const toml::node* linkFlags = table->get("link-flags"); linkFlags != nullptr) {
        return std::unexpected(errorAt(file, *linkFlags, dotted(key, "link-flags"), "a static library is not linked; write it under " + dotted(key, "public")));
    }
    if (auto known = rejectUnknownKeys(file, *table, key, KnownDefinitionKeys); ! known.has_value()) {
        return std::unexpected(known.error());
    }

    auto sources = readStringArray(file, *table, key, "src");
    if (! sources.has_value()) {
        return std::unexpected(sources.error());
    }
    LibraryDefinition definition;
    for (const StringField& source : *sources) {
        if (auto valid = validatePathInside(file, source, dotted(key, "src"), DependencyRoot); ! valid.has_value()) {
            return std::unexpected(valid.error());
        }
        definition.sources.emplace_back(source.value);
    }
    auto settings = parseSettings(file, *table, key, DependencyRoot);
    if (! settings.has_value()) {
        return std::unexpected(settings.error());
    }
    definition.settings = std::move(*settings);
    auto publicSettings = parsePublicSettings(file, *table, key, DependencyRoot);
    if (! publicSettings.has_value()) {
        return std::unexpected(publicSettings.error());
    }
    definition.publicSettings = std::move(*publicSettings);
    return definition;
}

/**
 * Read what the entry in @p table gives a build by CMake: libs and
 * cmake-args.
 */
std::expected<void, ManifestError> parseCmakeKeys(const std::filesystem::path& file,
                                                  const toml::table& table,
                                                  const std::string_view prefix,
                                                  Dependency& dependency)
{
    auto libraries = readStringArray(file, table, prefix, "libs");
    if (! libraries.has_value()) {
        return std::unexpected(libraries.error());
    }
    for (StringField& library : *libraries) {
        if (auto valid = validateName(file, library, dotted(prefix, "libs")); ! valid.has_value()) {
            return std::unexpected(valid.error());
        }
        dependency.cmakeLibraries.push_back(std::move(library.value));
    }
    auto arguments = readStrings(file, table, prefix, "cmake-args");
    if (! arguments.has_value()) {
        return std::unexpected(arguments.error());
    }
    dependency.cmakeArguments = std::move(*arguments);
    return {};
}

/**
 * Read what the entry in @p table says of how the dependency is built:
 * public, build, libs and cmake-args, and its lib table. A lib table beside
 * build = "cmake" is reported, as CMake would build the dependency anyway, and
 * so are libs and cmake-args beside a lib table, as scrap builds that itself.
 */
std::expected<void, ManifestError> parseBuild(const std::filesystem::path& file,
                                              const toml::table& table,
                                              const std::string_view prefix,
                                              Dependency& dependency)
{
    if (const toml::node* node = table.get("public"); node != nullptr) {
        const auto value = node->value<bool>();
        if (! value.has_value()) {
            return std::unexpected(errorAt(file, *node, dotted(prefix, "public"), "must be true or false"));
        }
        dependency.forwardsPublicSettings = *value;
    }
    if (const toml::node* node = table.get("build"); node != nullptr) {
        auto build = readString(file, *node, dotted(prefix, "build"));
        if (! build.has_value()) {
            return std::unexpected(build.error());
        }
        if (build->value != CmakeBuild) {
            return std::unexpected(errorAt(file, *node, dotted(prefix, "build"), "unsupported way to build; expected \"" + std::string{ CmakeBuild } + '"'));
        }
        dependency.buildsWithCmake = true;
    }

    if (auto given = parseCmakeKeys(file, table, prefix, dependency); ! given.has_value()) {
        return given;
    }

    auto definition = parseDefinition(file, table, prefix);
    if (! definition.has_value()) {
        return std::unexpected(definition.error());
    }
    if (dependency.buildsWithCmake && definition->has_value()) {
        return std::unexpected(errorAt(file, *table.get("lib"), dotted(prefix, "lib"), "is not used, as build = \"cmake\" has CMake build the dependency; remove one of them"));
    }
    if (definition->has_value()) {
        for (const std::string_view key : { "libs", "cmake-args" }) {
            if (const toml::node* node = table.get(key); node != nullptr) {
                return std::unexpected(errorAt(file, *node, dotted(prefix, key), "is not used, as scrap builds the dependency from " + dotted(prefix, "lib") + "; remove one of them"));
            }
        }
    }
    dependency.definition = std::move(*definition);
    return {};
}

/**
 * Read the entry of [dependencies] named @p name.
 */
std::expected<Dependency, ManifestError> parseEntry(const std::filesystem::path& file, const std::string_view name, const toml::node& node)
{
    if (name.empty()) {
        return std::unexpected(errorAt(file, node, "dependencies", "must not hold an empty name"));
    }
    const std::string prefix = dotted("dependencies", name);
    if (auto valid = validateName(file, StringField{ .value = std::string{ name }, .node = &node }, prefix); ! valid.has_value()) {
        return std::unexpected(valid.error());
    }
    if (node.is_string()) {
        return std::unexpected(errorAt(file, node, prefix, R"(is kept for the name and version of an official registry; write the dependency with git, url or path, such as { git = "<repository>", tag = "<tag>" }, { url = "<archive>", sha256 = "<hash>" } or { path = "<directory>" })"));
    }
    const toml::table* table = node.as_table();
    if (table == nullptr) {
        return std::unexpected(errorAt(file, node, prefix, "must be a table that names one of " + joined(SourceKeys, ", ")));
    }
    if (auto later = rejectLaterKeys(file, *table, prefix); ! later.has_value()) {
        return std::unexpected(later.error());
    }
    if (auto known = rejectUnknownKeys(file, *table, prefix, KnownDependencyKeys); ! known.has_value()) {
        return std::unexpected(known.error());
    }

    auto source = parseSource(file, *table, prefix);
    if (! source.has_value()) {
        return std::unexpected(source.error());
    }
    Dependency dependency{ .name = std::string{ name },
                           .source = std::move(*source),
                           .forwardsPublicSettings = false,
                           .buildsWithCmake = false,
                           .cmakeLibraries = {},
                           .cmakeArguments = {},
                           .definition = std::nullopt };
    if (auto build = parseBuild(file, *table, prefix, dependency); ! build.has_value()) {
        return std::unexpected(build.error());
    }
    return dependency;
}

}  // anonymous namespace

std::expected<GitSource, ManifestError> parseGitSource(const std::filesystem::path& file, const toml::table& table, const std::string_view prefix)
{
    auto repository = requireString(file, table, prefix, "git");
    if (! repository.has_value()) {
        return std::unexpected(repository.error());
    }
    auto point = theOneOf(file, table, prefix, GitPointKeys);
    if (! point.has_value()) {
        return std::unexpected(point.error());
    }
    GitSource source{ .repository = std::move(repository->value), .point = GitPointKind::DefaultBranch, .pointName = {} };
    const std::optional<std::string_view> key = *point;
    if (! key.has_value()) {
        return source;
    }
    auto name = requireString(file, table, prefix, *key);
    if (! name.has_value()) {
        return std::unexpected(name.error());
    }
    source.point = pointKindOf(*key);
    source.pointName = std::move(name->value);
    if (source.point == GitPointKind::Commit) {
        source.pointName = lowercased(std::move(source.pointName));
        if (! Digest::isCommitId(source.pointName)) {
            return std::unexpected(errorAt(file, *name->node, dotted(prefix, *key), "must be the full id of a commit, 40 or 64 hexadecimal digits, as git rev-parse prints it; name a tag with tag and a branch with branch"));
        }
    }
    return source;
}

std::optional<std::string_view> gitPointKeyOf(const GitPointKind point)
{
    switch (point) {
    case GitPointKind::Tag:
        return "tag";
    case GitPointKind::Branch:
        return "branch";
    case GitPointKind::Commit:
        return "rev";
    case GitPointKind::DefaultBranch:
        break;
    }
    return std::nullopt;
}

std::expected<std::vector<Dependency>, ManifestError> parseDependencies(const std::filesystem::path& file, const toml::table& root)
{
    const toml::node* node = root.get("dependencies");
    if (node == nullptr) {
        return std::vector<Dependency>{};
    }
    const toml::table* table = node->as_table();
    if (table == nullptr) {
        return std::unexpected(errorAt(file, *node, "dependencies", "must be a table"));
    }

    std::vector<Dependency> dependencies;
    for (const auto& [key, value] : *table) {
        auto dependency = parseEntry(file, key.str(), value);
        if (! dependency.has_value()) {
            return std::unexpected(dependency.error());
        }
        dependencies.push_back(std::move(*dependency));
    }
    return dependencies;
}

}  // namespace scrap::Project
