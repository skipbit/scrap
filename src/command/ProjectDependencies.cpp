#include "command/ProjectDependencies.h"

#include "command/DependencyDiagnostic.h"
#include "command/DependencyFetch.h"
#include "command/DependencyOptions.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/DependencyUse.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * The library target of the scrap project @p dependency with its sources,
 * or nothing when they cannot be decided, which is reported.
 */
std::expected<Project::TargetSources, int> collectedLibraryTarget(const Project::LoadedProject& project, const Project::ResolvedDependency& dependency)
{
    // Every target is collected, so the library leaves out the entry points
    // of the executables of the dependency.
    auto collected = Project::collectSources((project.root / dependency.root).lexically_normal(), dependency.targets);
    if (! collected.has_value()) {
        std::cerr << renderSourceCollectionError(collected.error());
        return std::unexpected(1);
    }
    const auto library = std::ranges::find(collected->targets, Project::TargetKind::Library, [](const Project::TargetSources& each) {
        return each.target.kind;
    });
    return std::move(*library);
}

/**
 * The library target of @p dependency with its sources, placed where the
 * dependency is. Sources that cannot be decided, or a scrap project left with
 * nothing to build its library from, are reported; a definition that lists no
 * sources describes a library of headers alone.
 */
std::expected<Project::TargetSources, int> libraryTargetOf(const Project::LoadedProject& project,
                                                           const Project::ResolvedDependency& dependency,
                                                           const Project::DependencyGraph& graph)
{
    auto library = dependency.listedSources.has_value() ? Project::definedLibraryTarget(dependency.library, *dependency.listedSources) : collectedLibraryTarget(project, dependency);
    if (! library.has_value()) {
        return std::unexpected(library.error());
    }
    Project::TargetSources entry = std::move(*library);
    if (entry.sources.empty() && ! dependency.listedSources.has_value()) {
        std::cerr << renderLibraryWithoutSources(entry.target.name);
        return std::unexpected(1);
    }
    return Project::finishLibraryTarget(dependency, graph, std::move(entry));
}

}  // anonymous namespace

std::expected<std::vector<Project::TargetSources>, int> withDependencies(const RuntimeEnvironment& env,
                                                                         const Project::LoadedProject& project,
                                                                         std::vector<Project::TargetSources> targets,
                                                                         const DependencyOptions& options)
{
    const auto loaded = Project::loadLockfile(project.root);
    if (! loaded.has_value()) {
        std::cerr << renderLockfileError(loaded.error());
        return std::unexpected(1);
    }
    const Project::Lockfile before = loaded->value_or(Project::Lockfile{});
    const auto graph = Project::resolveDependencyGraph(project.root, project.manifest, sourceObtainersFor(env, before, options));
    if (! graph.has_value()) {
        std::cerr << renderDependencyGraphError(graph.error());
        return std::unexpected(1);
    }
    const Project::Lockfile after = Project::lockfileOf(*graph);
    if (options.locked && (after != before)) {
        std::cerr << renderLockfileOutdated(before, after);
        return std::unexpected(1);
    }

    targets = Project::withLibrariesOfDependencies(std::move(targets), project.manifest.dependencies, *graph);
    for (const Project::ResolvedDependency& dependency : graph->dependencies) {
        auto library = libraryTargetOf(project, dependency, *graph);
        if (! library.has_value()) {
            return std::unexpected(library.error());
        }
        targets.push_back(std::move(*library));
    }

    if (options.locked) {
        return targets;
    }
    if (const std::error_code stored = Project::storeLockfile(project.root, after); stored) {
        std::cerr << renderLockfileWriteFailure(stored);
        return std::unexpected(1);
    }
    return targets;
}

}  // namespace scrap::Command
