#pragma once

#include "project/LanguageStandard.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace scrap::Project {

/**
 * @brief The archive a dependency is fetched as.
 */
struct FetchedArchive {
    std::string url;
    std::string sha256;  ///< In lowercase hexadecimal.
};

/**
 * @brief The commit of a git repository a dependency is fetched as.
 */
struct FetchedCommit {
    GitSource source;    ///< As the manifest that first asks for it declares it.
    std::string commit;  ///< Its full id.
};

/**
 * @brief What the files of a fetched dependency are.
 */
using FetchedContent = std::variant<FetchedArchive, FetchedCommit>;

/**
 * @brief What the declaration of a dependency that CMake builds says of it.
 */
struct CmakeBuild {
    std::vector<std::string> libraries;  ///< What to link of what it installs.
    std::vector<std::string> arguments;  ///< Those it is configured with.

    friend bool operator==(const CmakeBuild&, const CmakeBuild&) = default;
};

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
    std::optional<CmakeBuild> cmake;        ///< How CMake builds it, when it does.
    std::optional<FetchedContent> fetched;  ///< What its files are, when it is fetched.
    /// The name of the fetched dependency that holds it, when one does.
    std::optional<std::string> partOf;
};

/**
 * @brief The dependencies of a project and of its dependencies, each after
 *        those it uses.
 */
struct DependencyGraph {
    std::vector<ResolvedDependency> dependencies;
};

/**
 * @brief Where a dependency that is fetched comes from.
 */
using RemoteSource = std::variant<GitSource, UrlSource>;

/**
 * @brief A dependency, and the project that asks for it.
 */
struct DependencyRequest {
    std::string name;
    std::string requiredBy;  ///< The package name of the project whose manifest declares it.
    /// Where it was looked for, as ResolvedDependency::root names it; for one
    /// fetched, where its files are kept, or nothing before they are.
    std::filesystem::path path;
    std::optional<RemoteSource> remote;  ///< Where it is fetched from, when it is.
};

/**
 * @brief An archive unpacked for a dependency.
 */
struct UnpackedArchive {
    std::filesystem::path root;  ///< The root of the dependency in it, absolute.
    std::string sha256;          ///< Of the archive, in lowercase hexadecimal.
};

/**
 * @brief The files of a commit kept for a dependency.
 */
struct StoredCommit {
    std::filesystem::path root;  ///< The root of the dependency, absolute.
    std::string commit;          ///< Its full id.
};

/**
 * @brief What obtaining the source of a dependency was doing when it failed.
 */
enum class ObtainStep : std::uint8_t {
    Fetch,  ///< Getting it from where it is served.
    Store,  ///< Keeping it on this machine.
};

/**
 * @brief Why the source of a dependency could not be obtained, in the words of
 *        its report.
 */
struct SourceNotObtained {
    ObtainStep step = ObtainStep::Fetch;
    std::string reason;  ///< To follow "cannot fetch ...:" or "cannot store ...:".
    std::string note;    ///< The lines that say more of the reason, each ending in a newline; often empty.
    std::string hint;    ///< The lines that say what to do next, each ending in a newline.
};

/**
 * @brief Obtains the archive a dependency is fetched as, unpacked.
 */
using ArchiveObtainer = std::function<std::expected<UnpackedArchive, SourceNotObtained>(const DependencyRequest& request, const UrlSource& source)>;

/**
 * @brief Obtains the commit a git dependency names, with its files in place.
 */
using CommitObtainer = std::function<std::expected<StoredCommit, SourceNotObtained>(const DependencyRequest& request, const GitSource& source)>;

/**
 * @brief What obtains the dependencies that are fetched.
 */
struct SourceObtainers {
    ArchiveObtainer archive;
    CommitObtainer commit;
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
 * @brief A dependency is declared to be built with CMake, and has no
 *        CMakeLists.txt.
 */
struct DependencyWithoutCmakeLists {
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
 * @brief A dependency is a scrap project, yet its declaration has libs or
 *        cmake-args, which only a build by CMake uses.
 */
struct DependencyCmakeKeysUnused {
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
 *        a definition, from two definitions, at two standards, by CMake and by
 *        scrap, or with other libs or cmake-args.
 */
struct DependencyBuiltTwoWays {
    DependencyRequest first;
    DependencyRequest second;
};

/**
 * @brief The archive or the commit of a dependency could not be obtained.
 */
struct DependencyNotFetched {
    DependencyRequest request;
    SourceNotObtained failure;
};

/**
 * @brief A fetched dependency, or one it holds, declares a path outside its
 *        root.
 */
struct DependencyOutsideFetched {
    DependencyRequest request;
    std::string fetched;                ///< The name of the fetched dependency.
    std::filesystem::path fetchedRoot;  ///< Where its files are kept.
};

/**
 * @brief A dependency uses, through its dependencies, the project that uses
 *        it.
 */
struct DependencyCycle {
    std::vector<std::string> names;  ///< From the first project of the cycle back to it.
};

/**
 * @brief Why the graph of dependencies could not be resolved.
 */
using DependencyGraphError = std::variant<ProjectUnresolved,
                                          DependencyUnreadable,
                                          DependencyManifestInvalid,
                                          DependencyWithoutBuild,
                                          DependencyWithoutCmakeLists,
                                          DependencyNamedOtherwise,
                                          DependencyWithoutLibrary,
                                          DependencyWithSeveralLibraries,
                                          DependencyCmakeKeysUnused,
                                          DependencyConflict,
                                          DependencyBuiltTwoWays,
                                          DependencyCycle,
                                          DependencyNotFetched,
                                          DependencyOutsideFetched>;

/**
 * @brief Read the dependencies of a project, and theirs, from the
 *        directories they name or the archives and commits they are
 *        fetched as.
 *
 * A path is taken against the root of the project that declares it. A
 * dependency with a definition is built from the sources it lists, at the
 * standards of the project that declares it, and declares no dependencies;
 * a manifest it has must name it. So is one that CMake builds, as its
 * declaration says or as it has a CMakeLists.txt and no manifest. Any other dependency is a scrap project
 * whose package name is the name it is asked for by and that builds one
 * library. One name names one project in the whole graph, the project itself
 * among them, compared by where the file system resolves it, by its URL and
 * the SHA-256 of its archive, or by its repository and the tag, branch or
 * commit named, and every declaration of a name builds it the same way. Each
 * archive and commit is obtained once, when its name is first asked for. A
 * path that a fetched dependency, or one it holds, declares must be inside
 * the root of the fetched one, and names a part of it.
 *
 * @param projectRoot The root of the project, absolute.
 * @param manifest Its manifest.
 * @param obtainers What obtains each fetched dependency.
 * @return The dependencies, each after those it uses, or the first reason
 *         the graph cannot be resolved.
 */
[[nodiscard]] std::expected<DependencyGraph, DependencyGraphError> resolveDependencyGraph(const std::filesystem::path& projectRoot,
                                                                                          const Manifest& manifest,
                                                                                          const SourceObtainers& obtainers);

}  // namespace scrap::Project
