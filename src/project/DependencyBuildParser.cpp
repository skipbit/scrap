#include "project/DependencyBuildParser.h"

#include "project/Manifest.h"
#include "project/ManifestError.h"
#include "project/ManifestFields.h"

#include <toml++/toml.hpp>

#include <array>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Project {

namespace {

/// Keys the lib table of an entry takes: those of [[lib]] but name.
constexpr std::array<std::string_view, 7> KnownDefinitionKeys{ "src", "include-dirs", "defines", "compile-flags", "c-compile-flags", "cpp-compile-flags", "public" };

/// What the paths of a definition are relative to, as a message names it.
constexpr std::string_view DependencyRoot = "the root of the dependency";

/// The way to build that build names.
constexpr std::string_view CmakeBuild = "cmake";

/**
 * Read whether build asks CMake to build the dependency.
 */
bool readBuildsWithCmake(const std::filesystem::path& file, const toml::table& table, const std::string_view prefix, std::vector<ManifestError>& errors)
{
    const toml::node* node = table.get("build");
    if (node == nullptr) {
        return false;
    }
    auto build = readString(file, *node, dotted(prefix, "build"));
    if (! build.has_value()) {
        errors.push_back(std::move(build.error()));
        return false;
    }
    if (build->value != CmakeBuild) {
        errors.push_back(errorAt(file, *node, dotted(prefix, "build"), "unsupported way to build; expected \"" + std::string{ CmakeBuild } + '"'));
        return false;
    }
    return true;
}

/**
 * Read the names of libraries at libs.
 */
std::vector<std::string> readCmakeLibraries(const std::filesystem::path& file,
                                            const toml::table& table,
                                            const std::string_view prefix,
                                            std::vector<ManifestError>& errors)
{
    std::vector<std::string> names;
    for (StringField& library : readStringArray(file, table, prefix, "libs", errors)) {
        if (auto valid = validateName(file, library, dotted(prefix, "libs")); ! valid.has_value()) {
            errors.push_back(std::move(valid.error()));
            continue;
        }
        names.push_back(std::move(library.value));
    }
    return names;
}

/**
 * Read the library the dependency is built as, from its lib table, if it has
 * one.
 */
std::optional<LibraryDefinition> readDefinition(const std::filesystem::path& file,
                                                const toml::table& entry,
                                                const std::string_view prefix,
                                                std::vector<ManifestError>& errors)
{
    const toml::node* node = entry.get("lib");
    if (node == nullptr) {
        return std::nullopt;
    }
    const std::string key = dotted(prefix, "lib");
    const toml::table* table = node->as_table();
    if (table == nullptr) {
        errors.push_back(errorAt(file, *node, key, "must be a table"));
        return std::nullopt;
    }
    constexpr std::array<std::string_view, 1> Misplaced{ "link-flags" };
    if (const toml::node* linkFlags = table->get("link-flags"); linkFlags != nullptr) {
        errors.push_back(errorAt(file, *linkFlags, dotted(key, "link-flags"), "a static library is not linked; write it under " + dotted(key, "public")));
    }
    reportUnknownKeys(file, *table, key, KnownDefinitionKeys, errors, Misplaced);
    return LibraryDefinition{
        .sources = readPaths(file, *table, key, "src", DependencyRoot, errors),
        .settings = readSettings(file, *table, key, DependencyRoot, errors),
        .publicSettings = readPublicSettings(file, *table, key, DependencyRoot, errors),
    };
}

/**
 * Add to @p errors the keys of @p table that another of its keys leaves
 * without a use.
 */
void reportUnusedKeys(const std::filesystem::path& file,
                      const toml::table& table,
                      const std::string_view prefix,
                      const DependencyBuild& build,
                      std::vector<ManifestError>& errors)
{
    if (! build.definition.has_value()) {
        return;
    }
    if (build.withCmake) {
        errors.push_back(errorAt(file, *table.get("lib"), dotted(prefix, "lib"), "is not used, as build = \"cmake\" has CMake build the dependency; remove one of them"));
        return;
    }
    for (const std::string_view key : { "libs", "cmake-args" }) {
        if (const toml::node* node = table.get(key); node != nullptr) {
            errors.push_back(errorAt(file, *node, dotted(prefix, key), "is not used, as scrap builds the dependency from " + dotted(prefix, "lib") + "; remove one of them"));
        }
    }
}

}  // anonymous namespace

DependencyBuild readDependencyBuild(const std::filesystem::path& file,
                                    const toml::table& table,
                                    const std::string_view prefix,
                                    std::vector<ManifestError>& errors)
{
    DependencyBuild build{
        .withCmake = readBuildsWithCmake(file, table, prefix, errors),
        .cmakeLibraries = readCmakeLibraries(file, table, prefix, errors),
        .cmakeArguments = readStrings(file, table, prefix, "cmake-args", errors),
        .definition = readDefinition(file, table, prefix, errors),
    };
    reportUnusedKeys(file, table, prefix, build, errors);
    return build;
}

}  // namespace scrap::Project
