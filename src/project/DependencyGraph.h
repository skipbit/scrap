#pragma once

#include "project/LanguageStandard.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace scrap::Project {

/**
 * @brief A dependency of the graph of a project, and what its build reads.
 */
struct ResolvedDependency {
    std::string name;
    /// Where it is, as the commands of the build name it: relative to the
    /// project root and lexically normal, or absolute.
    std::filesystem::path root;
    Target library;                        ///< The one library it builds.
    std::vector<Target> targets;           ///< Every target of its project, whose sources are collected together.
    std::vector<Dependency> dependencies;  ///< Those it declares itself.
    LanguageStandard standard = LanguageStandard::Cxx23;
    CStandard cStandard = CStandard::C17;
    /// The sources its definition lists, relative to its root; nothing when
    /// those of its targets are collected.
    std::optional<std::vector<std::filesystem::path>> listedSources;
    /// Whether its standards are those of the project that declares it rather
    /// than its own.
    bool takesStandardsOfDeclarer = false;
};

/**
 * @brief The dependencies of a project and of its dependencies, each after
 *        those it uses.
 */
struct DependencyGraph {
    std::vector<ResolvedDependency> dependencies;
};

/**
 * @brief A dependency, and the project that asks for it.
 */
struct DependencyRequest {
    std::string name;
    std::string requiredBy;      ///< The package name of the project whose manifest declares it.
    std::filesystem::path path;  ///< Where it was looked for, as ResolvedDependency::root names it.
};

/**
 * @brief The directory of the project itself cannot be resolved, so a
 *        dependency cannot be told apart from it.
 */
struct ProjectUnresolved {
    std::filesystem::path root;  ///< The project root as it was given.
    std::string reason;
};

/**
 * @brief The directory a path dependency names cannot be read as a project.
 */
struct DependencyUnreadable {
    DependencyRequest request;
    std::string reason;
};

/**
 * @brief The manifest of a dependency cannot be read.
 */
struct DependencyManifestInvalid {
    DependencyRequest request;
    ManifestError error;
};

/**
 * @brief Nothing says how a dependency is built: it has no scrap.toml,
 *        CMakeLists.txt or definition.
 */
struct DependencyWithoutBuild {
    DependencyRequest request;
};

/**
 * @brief A dependency is a project of another name.
 */
struct DependencyNamedOtherwise {
    DependencyRequest request;
    std::string packageName;
};

/**
 * @brief A dependency is a project that builds no library.
 */
struct DependencyWithoutLibrary {
    DependencyRequest request;
};

/**
 * @brief A dependency is a project that builds more than one library.
 */
struct DependencyWithSeveralLibraries {
    DependencyRequest request;
};

/**
 * @brief One name is asked for from two places.
 */
struct DependencyConflict {
    DependencyRequest first;
    DependencyRequest second;
};

/**
 * @brief One dependency is declared to be built two ways: with and without
 *        a definition, from two definitions, or at two standards.
 */
struct DependencyBuiltTwoWays {
    DependencyRequest first;
    DependencyRequest second;
};

/**
 * @brief A dependency uses, through its dependencies, the project that uses
 *        it.
 */
struct DependencyCycle {
    std::vector<std::string> names;  ///< From the first project of the cycle back to it.
};

/**
 * @brief How a dependency is to be built that this version cannot build yet.
 */
enum class UnbuiltKind : std::uint8_t {
    Git,
    Url,
    Cmake,
};

/**
 * @brief A dependency this version does not build yet.
 */
struct DependencyNotBuiltYet {
    DependencyRequest request;
    UnbuiltKind kind = UnbuiltKind::Git;
};

/**
 * @brief Why the graph of dependencies could not be resolved.
 */
using DependencyGraphError = std::variant<ProjectUnresolved,
                                          DependencyUnreadable,
                                          DependencyManifestInvalid,
                                          DependencyWithoutBuild,
                                          DependencyNamedOtherwise,
                                          DependencyWithoutLibrary,
                                          DependencyWithSeveralLibraries,
                                          DependencyConflict,
                                          DependencyBuiltTwoWays,
                                          DependencyCycle,
                                          DependencyNotBuiltYet>;

/**
 * @brief Read the dependencies of a project, and theirs, from the
 *        directories they name.
 *
 * A path is taken against the root of the project that declares it. A
 * dependency with a definition is built from the sources it lists, at the
 * standards of the project that declares it, and declares no dependencies;
 * a manifest it has must name it. Any other dependency is a scrap project
 * whose package name is the name it is asked for by and that builds one
 * library. One name names one project in the whole graph, the project itself
 * among them, compared by where the file system resolves it, and every
 * declaration of a name builds it the same way.
 *
 * @param projectRoot The root of the project, absolute.
 * @param manifest Its manifest.
 * @return The dependencies, each after those it uses, or the first reason
 *         the graph cannot be resolved.
 */
[[nodiscard]] std::expected<DependencyGraph, DependencyGraphError> resolveDependencyGraph(const std::filesystem::path& projectRoot, const Manifest& manifest);

}  // namespace scrap::Project
