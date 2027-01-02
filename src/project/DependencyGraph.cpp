#include "project/DependencyGraph.h"

#include "project/LanguageStandard.h"
#include "project/Manifest.h"
#include "project/ManifestParser.h"
#include "project/ProjectLocator.h"

#include <algorithm>
#include <cstddef>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Project {

namespace {

/// The file whose presence says CMake can build a directory.
constexpr std::string_view CmakeListsName = "CMakeLists.txt";

/**
 * A project of the graph whose dependencies are being read.
 */
struct Visit {
    /// The dependency as the graph lists it; for the project itself, only its
    /// name, dependencies and standards.
    ResolvedDependency dependency;
    std::size_t next = 0;  ///< The index of the next of its dependencies to read.
};

/**
 * The name of the project @p visit reads.
 */
const std::string& nameOf(const Visit& visit)
{
    return visit.dependency.name;
}

/**
 * The project that declares a dependency, copied out of its visit, as
 * visiting the dependency may move the visit.
 */
struct Declarer {
    std::string name;
    std::filesystem::path root;  ///< Where paths it declares are taken from.
    LanguageStandard standard;   ///< That at which a definition it declares is built.
    CStandard cStandard;         ///< That at which a definition it declares is built.
    /// The name of the fetched dependency that is it or holds it, when one
    /// is.
    std::optional<std::string> fetchedOwner;
};

/**
 * How a declaration builds a dependency: from its definition at the standards
 * of the project declaring it, or, without one, with CMake or as the manifest
 * of the dependency says, with what the declaration gives CMake.
 */
struct DeclaredBuild {
    bool withCmake = false;
    CmakeBuild cmake;
    std::optional<LibraryDefinition> definition;
    LanguageStandard standard{};
    CStandard cStandard{};

    friend bool operator==(const DeclaredBuild&, const DeclaredBuild&) = default;
};

/**
 * What the declaration of @p dependency gives CMake.
 */
CmakeBuild cmakeBuildOf(const Dependency& dependency)
{
    return CmakeBuild{ .libraries = dependency.build.cmakeLibraries, .arguments = dependency.build.cmakeArguments };
}

/**
 * What resolving the graph has found for one name.
 */
struct Known {
    DependencyRequest request;              ///< The first request of the name.
    std::filesystem::path location;         ///< Where the file system resolves the name.
    std::optional<FetchedContent> fetched;  ///< What the files of the name are, when it is fetched.
    std::optional<DeclaredBuild> build;     ///< How the first request builds it; empty for the project itself.
};

/**
 * What resolving the graph has found so far.
 */
struct Resolution {
    std::filesystem::path projectRoot;
    std::map<std::string, Known, std::less<>> known;
    std::vector<Visit> visits;  ///< From the project to the one being read.
    DependencyGraph graph;
    SourceObtainers obtainers;
};

/**
 * Where @p path, written in the manifest of the project at @p base, is, as
 * the commands of the build name it.
 */
std::filesystem::path locate(const std::filesystem::path& base, const std::filesystem::path& path)
{
    return path.is_absolute() ? path.lexically_normal() : (base / path).lexically_normal();
}

/**
 * Whether the dependency @p request names, whose directory the file system
 * resolves at @p directory, has a manifest.
 */
std::expected<bool, DependencyGraphError> hasManifest(const DependencyRequest& request, const std::filesystem::path& directory)
{
    std::error_code ec;
    if (! std::filesystem::is_directory(directory, ec)) {
        return std::unexpected(DependencyUnreadable{ .request = request, .reason = ec ? ec.message() : "it is not a directory" });
    }
    const bool found = std::filesystem::exists(directory / ManifestFileName, ec);
    if (ec) {
        return std::unexpected(DependencyUnreadable{ .request = request, .reason = ec.message() });
    }
    return found;
}

/**
 * How @p declarer builds @p dependency, which @p request names and whose
 * files are in @p directory. Without a manifest there, CMake builds it whether
 * or not the declaration says so.
 */
std::expected<DeclaredBuild, DependencyGraphError> buildOf(const Declarer& declarer, const Dependency& dependency, const DependencyRequest& request, const std::filesystem::path& directory)
{
    DeclaredBuild build{ .withCmake = dependency.build.withCmake,
                         .cmake = cmakeBuildOf(dependency),
                         .definition = dependency.build.definition };
    if (build.definition.has_value()) {
        build.standard = declarer.standard;
        build.cStandard = declarer.cStandard;
        return build;
    }
    const auto found = hasManifest(request, directory);
    if (! found.has_value()) {
        return std::unexpected(found.error());
    }
    build.withCmake = build.withCmake || ! *found;
    return build;
}

/**
 * The manifest of the dependency @p request names, in @p directory, which
 * must name it.
 */
std::expected<Manifest, DependencyGraphError> loadManifestNamed(const DependencyRequest& request, const std::filesystem::path& directory)
{
    auto manifest = loadManifest(directory / ManifestFileName);
    if (! manifest.has_value()) {
        return std::unexpected(DependencyManifestInvalid{ .request = request, .error = std::move(manifest.error()) });
    }
    if (manifest->package.name != request.name) {
        return std::unexpected(DependencyNamedOtherwise{ .request = request, .packageName = manifest->package.name });
    }
    return std::move(*manifest);
}

/**
 * Check that the manifest in @p directory names the dependency @p request
 * names, reading nothing else of it.
 */
std::expected<void, DependencyGraphError> checkPackageName(const DependencyRequest& request, const std::filesystem::path& directory)
{
    auto name = loadPackageName(directory / ManifestFileName);
    if (! name.has_value()) {
        return std::unexpected(DependencyManifestInvalid{ .request = request, .error = std::move(name.error()) });
    }
    if (*name != request.name) {
        return std::unexpected(DependencyNamedOtherwise{ .request = request, .packageName = std::move(*name) });
    }
    return {};
}

/**
 * Check that a manifest in @p directory, if there is one, names the
 * dependency @p request names. Nothing else of it is read, as the dependency
 * is not built from it.
 */
std::expected<void, DependencyGraphError> checkNameIfStated(const DependencyRequest& request, const std::filesystem::path& directory)
{
    const auto found = hasManifest(request, directory);
    if (! found.has_value()) {
        return std::unexpected(found.error());
    }
    return *found ? checkPackageName(request, directory) : std::expected<void, DependencyGraphError>{};
}

/**
 * Whether the dependency @p request names has a CMakeLists.txt in
 * @p directory.
 */
std::expected<bool, DependencyGraphError> hasCmakeLists(const DependencyRequest& request, const std::filesystem::path& directory)
{
    std::error_code ec;
    const bool found = std::filesystem::exists(directory / CmakeListsName, ec);
    if (ec) {
        return std::unexpected(DependencyUnreadable{ .request = request, .reason = ec.message() });
    }
    return found;
}

/**
 * Whether the dependency @p request names, to be built with CMake, has a
 * CMakeLists.txt in @p directory, after checking that a manifest there, if
 * there is one, names it.
 */
std::expected<bool, DependencyGraphError> checkCmakeDependency(const DependencyRequest& request, const std::filesystem::path& directory)
{
    if (auto named = checkNameIfStated(request, directory); ! named.has_value()) {
        return std::unexpected(std::move(named.error()));
    }
    return hasCmakeLists(request, directory);
}

/**
 * The dependency @p request names, built with CMake as @p dependency says.
 */
ResolvedDependency cmakeDependencyOf(const DependencyRequest& request, const Dependency& dependency)
{
    return ResolvedDependency{ .name = request.name,
                               .root = request.path,
                               .library = Target{ .kind = TargetKind::Library, .name = request.name, .source = {}, .settings = {}, .publicSettings = {} },
                               .targets = {},
                               .dependencies = {},
                               .standard = LanguageStandard::Cxx23,
                               .cStandard = CStandard::C17,
                               .listedSources = std::nullopt,
                               // scrap does not compile the sources of a CMake dependency, so no standard is checked.
                               .takesStandardsOfDeclarer = true,
                               .cmake = cmakeBuildOf(dependency),
                               .fetched = std::nullopt,
                               .partOf = std::nullopt };
}

/**
 * The dependency @p request names, built from @p definition at the standards
 * of @p declarer. A manifest in @p directory is read only for its name.
 */
std::expected<ResolvedDependency, DependencyGraphError> readDefinedDependency(const Declarer& declarer,
                                                                              const DependencyRequest& request,
                                                                              const std::filesystem::path& directory,
                                                                              const LibraryDefinition& definition)
{
    if (auto named = checkNameIfStated(request, directory); ! named.has_value()) {
        return std::unexpected(std::move(named.error()));
    }
    const Target library{ .kind = TargetKind::Library,
                          .name = request.name,
                          .source = {},
                          .settings = definition.settings,
                          .publicSettings = definition.publicSettings };
    return ResolvedDependency{ .name = request.name,
                               .root = request.path,
                               .library = library,
                               .targets = {},
                               .dependencies = {},
                               .standard = declarer.standard,
                               .cStandard = declarer.cStandard,
                               .listedSources = definition.sources,
                               .takesStandardsOfDeclarer = true,
                               .cmake = std::nullopt,
                               .fetched = std::nullopt,
                               .partOf = std::nullopt };
}

/**
 * The dependency @p request names, declared as @p dependency without a
 * definition: the scrap project in @p directory, or the CMake project when the
 * declaration asks for it or there is no scrap project.
 */
std::expected<ResolvedDependency, DependencyGraphError> readDependency(const DependencyRequest& request, const std::filesystem::path& directory, const Dependency& dependency)
{
    if (dependency.build.withCmake) {
        const auto found = checkCmakeDependency(request, directory);
        if (! found.has_value()) {
            return std::unexpected(found.error());
        }
        if (! *found) {
            return std::unexpected(DependencyWithoutCmakeLists{ .request = request });
        }
        return cmakeDependencyOf(request, dependency);
    }
    const auto found = hasManifest(request, directory);
    if (! found.has_value()) {
        return std::unexpected(found.error());
    }
    if (! *found) {
        const auto buildable = checkCmakeDependency(request, directory);
        if (! buildable.has_value()) {
            return std::unexpected(buildable.error());
        }
        if (! *buildable) {
            return std::unexpected(DependencyWithoutBuild{ .request = request });
        }
        return cmakeDependencyOf(request, dependency);
    }
    if (cmakeBuildOf(dependency) != CmakeBuild{}) {
        return std::unexpected(DependencyCmakeKeysUnused{ .request = request });
    }
    auto manifest = loadManifestNamed(request, directory);
    if (! manifest.has_value()) {
        return std::unexpected(std::move(manifest.error()));
    }
    const auto libraries = std::ranges::count(manifest->targets, TargetKind::Library, &Target::kind);
    if (libraries == 0) {
        return std::unexpected(DependencyWithoutLibrary{ .request = request });
    }
    if (libraries > 1) {
        return std::unexpected(DependencyWithSeveralLibraries{ .request = request });
    }
    Target library = *std::ranges::find(manifest->targets, TargetKind::Library, &Target::kind);
    return ResolvedDependency{ .name = request.name,
                               .root = request.path,
                               .library = std::move(library),
                               .targets = std::move(manifest->targets),
                               .dependencies = std::move(manifest->dependencies),
                               .standard = manifest->package.standard,
                               .cStandard = manifest->package.cStandard,
                               .listedSources = std::nullopt,
                               .takesStandardsOfDeclarer = false,
                               .cmake = std::nullopt,
                               .fetched = std::nullopt,
                               .partOf = std::nullopt };
}

/**
 * The cycle that asking for @p name again closes, from where it was first
 * asked for among @p visits.
 */
DependencyCycle cycleTo(const std::vector<Visit>& visits, const std::string& name)
{
    const auto first = std::ranges::find(visits, name, nameOf);
    std::vector<std::string> names;
    for (auto visit = first; visit != visits.end(); ++visit) {
        names.push_back(visit->dependency.name);
    }
    names.push_back(name);
    return DependencyCycle{ .names = std::move(names) };
}

/**
 * How @p declarer asks for @p dependency, before anything is fetched for it.
 */
DependencyRequest requestOf(const Declarer& declarer, const Dependency& dependency)
{
    DependencyRequest request{ .name = dependency.name, .requiredBy = declarer.name, .path = {}, .remote = std::nullopt };
    if (const auto* git = std::get_if<GitSource>(&dependency.source); git != nullptr) {
        request.remote = *git;
    } else if (const auto* url = std::get_if<UrlSource>(&dependency.source); url != nullptr) {
        request.remote = *url;
    } else {
        request.path = locate(declarer.root, std::get<PathSource>(dependency.source).path);
    }
    return request;
}

/**
 * Where the file system resolves the directory of @p request.
 */
std::expected<std::filesystem::path, DependencyGraphError> locationOf(const Resolution& resolution, const DependencyRequest& request)
{
    std::error_code ec;
    std::filesystem::path location = std::filesystem::weakly_canonical((resolution.projectRoot / request.path).lexically_normal(), ec);
    if (ec) {
        return std::unexpected(DependencyUnreadable{ .request = request, .reason = ec.message() });
    }
    return location;
}

/**
 * Check that @p request, a path @p declarer declares, is inside the fetched
 * dependency that holds @p declarer, when one does.
 */
std::expected<void, DependencyGraphError> checkInsideFetched(const Resolution& resolution, const Declarer& declarer, const DependencyRequest& request)
{
    if (! declarer.fetchedOwner.has_value()) {
        return {};
    }
    const auto location = locationOf(resolution, request);
    if (! location.has_value()) {
        return std::unexpected(location.error());
    }
    const Known& owner = resolution.known.at(*declarer.fetchedOwner);
    if (std::ranges::mismatch(owner.location, *location).in1 == owner.location.end()) {
        return {};
    }
    return std::unexpected(DependencyOutsideFetched{ .request = request, .fetched = *declarer.fetchedOwner, .fetchedRoot = owner.request.path });
}

/**
 * Whether @p dependency, declared again, names the project read for its name:
 * the archive it was fetched as, the same point of the same repository, or the
 * directory it was read from.
 */
std::expected<bool, DependencyGraphError> namesTheSame(const Resolution& resolution, const Known& first, const Dependency& dependency, const DependencyRequest& request)
{
    if (const auto* url = std::get_if<UrlSource>(&dependency.source); url != nullptr) {
        const auto* archive = first.fetched.has_value() ? std::get_if<FetchedArchive>(&*first.fetched) : nullptr;
        return (archive != nullptr) && (archive->url == url->url) && (url->sha256.value_or(archive->sha256) == archive->sha256);
    }
    if (const auto* git = std::get_if<GitSource>(&dependency.source); git != nullptr) {
        const auto* commit = first.fetched.has_value() ? std::get_if<FetchedCommit>(&*first.fetched) : nullptr;
        return (commit != nullptr) && (commit->source == *git);
    }
    if (first.fetched.has_value()) {
        return false;
    }
    const auto location = locationOf(resolution, request);
    if (! location.has_value()) {
        return std::unexpected(location.error());
    }
    return first.location == *location;
}

/**
 * Check @p dependency, which @p declarer declares again, against the project
 * read for its name and how it is built.
 */
std::expected<void, DependencyGraphError> takeAgain(const Resolution& resolution, const Known& first, const Declarer& declarer, const Dependency& dependency, const DependencyRequest& request)
{
    const auto same = namesTheSame(resolution, first, dependency, request);
    if (! same.has_value()) {
        return std::unexpected(same.error());
    }
    if (! *same) {
        return std::unexpected(DependencyConflict{ .first = first.request, .second = request });
    }
    if (std::ranges::contains(resolution.visits, dependency.name, nameOf)) {
        return std::unexpected(cycleTo(resolution.visits, dependency.name));
    }
    const auto build = buildOf(declarer, dependency, request, first.location);
    if (! build.has_value()) {
        return std::unexpected(build.error());
    }
    if (first.build != *build) {
        return std::unexpected(DependencyBuiltTwoWays{ .first = first.request, .second = request });
    }
    return {};
}

/**
 * Obtain the archive or the commit @p dependency names when it is fetched,
 * and point @p request at where its files are kept.
 */
std::expected<std::optional<FetchedContent>, DependencyGraphError> obtain(Resolution& resolution, DependencyRequest& request, const Dependency& dependency)
{
    if (const auto* git = std::get_if<GitSource>(&dependency.source); git != nullptr) {
        auto stored = resolution.obtainers.commit(request, *git);
        if (! stored.has_value()) {
            return std::unexpected(DependencyNotFetched{ .request = request, .failure = std::move(stored.error()) });
        }
        request.path = stored->root;
        return FetchedCommit{ .source = *git, .commit = std::move(stored->commit) };
    }
    const auto* url = std::get_if<UrlSource>(&dependency.source);
    if (url == nullptr) {
        return std::nullopt;
    }
    auto unpacked = resolution.obtainers.archive(request, *url);
    if (! unpacked.has_value()) {
        return std::unexpected(DependencyNotFetched{ .request = request, .failure = std::move(unpacked.error()) });
    }
    request.path = unpacked->root;
    return FetchedArchive{ .url = url->url, .sha256 = std::move(unpacked->sha256) };
}

/**
 * Take @p dependency, which @p declarer declares: a name already read is
 * checked against what was read for it, and a new one is fetched when it is
 * fetched, read, and visited next.
 */
std::expected<void, DependencyGraphError> take(Resolution& resolution, const Declarer& declarer, const Dependency& dependency)
{
    DependencyRequest request = requestOf(declarer, dependency);
    if (std::holds_alternative<PathSource>(dependency.source)) {
        if (auto inside = checkInsideFetched(resolution, declarer, request); ! inside.has_value()) {
            return std::unexpected(std::move(inside.error()));
        }
    }
    if (const auto first = resolution.known.find(dependency.name); first != resolution.known.end()) {
        return takeAgain(resolution, first->second, declarer, dependency, request);
    }

    auto fetched = obtain(resolution, request, dependency);
    if (! fetched.has_value()) {
        return std::unexpected(std::move(fetched.error()));
    }
    const auto location = locationOf(resolution, request);
    if (! location.has_value()) {
        return std::unexpected(location.error());
    }
    const std::filesystem::path directory = (resolution.projectRoot / request.path).lexically_normal();
    auto read = dependency.build.definition.has_value() ? readDefinedDependency(declarer, request, directory, *dependency.build.definition) : readDependency(request, directory, dependency);
    if (! read.has_value()) {
        return std::unexpected(std::move(read.error()));
    }
    auto build = buildOf(declarer, dependency, request, directory);
    if (! build.has_value()) {
        return std::unexpected(std::move(build.error()));
    }
    read->partOf = fetched->has_value() ? std::nullopt : declarer.fetchedOwner;
    read->fetched = *fetched;
    resolution.known.emplace(dependency.name, Known{ .request = request, .location = *location, .fetched = std::move(*fetched), .build = std::move(*build) });
    resolution.visits.push_back(Visit{ .dependency = std::move(*read), .next = 0 });
    return {};
}

}  // anonymous namespace

std::expected<DependencyGraph, DependencyGraphError> resolveDependencyGraph(const std::filesystem::path& projectRoot,
                                                                            const Manifest& manifest,
                                                                            const SourceObtainers& obtainers)
{
    const std::string& name = manifest.package.name;
    Resolution resolution{ .projectRoot = projectRoot,
                           .known = {},
                           .visits = {},
                           .graph = {},
                           .obtainers = obtainers };
    std::error_code ec;
    std::filesystem::path location = std::filesystem::weakly_canonical(projectRoot, ec);
    if (ec) {
        return std::unexpected(ProjectUnresolved{ .root = projectRoot, .reason = ec.message() });
    }
    resolution.known.emplace(name,
                             Known{ .request = DependencyRequest{ .name = name, .requiredBy = {}, .path = ".", .remote = std::nullopt },
                                    .location = std::move(location),
                                    .fetched = std::nullopt,
                                    .build = std::nullopt });
    ResolvedDependency project{};
    project.name = name;
    project.dependencies = manifest.dependencies;
    project.standard = manifest.package.standard;
    project.cStandard = manifest.package.cStandard;
    resolution.visits.push_back(Visit{ .dependency = std::move(project), .next = 0 });

    // Each project is added once every dependency it declares has been, so
    // the graph lists each after those it uses.
    while (! resolution.visits.empty()) {
        Visit& visit = resolution.visits.back();
        if (visit.next == visit.dependency.dependencies.size()) {
            if (resolution.visits.size() > 1) {
                resolution.graph.dependencies.push_back(std::move(visit.dependency));
            }
            resolution.visits.pop_back();
            continue;
        }
        const Dependency dependency = visit.dependency.dependencies[visit.next++];
        const Declarer declarer{ .name = visit.dependency.name,
                                 .root = visit.dependency.root,
                                 .standard = visit.dependency.standard,
                                 .cStandard = visit.dependency.cStandard,
                                 .fetchedOwner = visit.dependency.fetched.has_value() ? std::optional{ visit.dependency.name } : visit.dependency.partOf };
        if (auto taken = take(resolution, declarer, dependency); ! taken.has_value()) {
            return std::unexpected(std::move(taken.error()));
        }
    }
    return std::move(resolution.graph);
}

}  // namespace scrap::Project
