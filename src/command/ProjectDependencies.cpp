#include "command/ProjectDependencies.h"

#include "command/DependencyDiagnostic.h"
#include "command/ProjectDiagnostic.h"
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
 * The library target of @p dependency with its sources, placed where the
 * dependency is. Sources that cannot be decided, or a library left with
 * nothing to build it from, are reported.
 */
std::expected<Project::TargetSources, int> libraryTargetOf(const Project::LoadedProject& project,
                                                           const Project::ResolvedDependency& dependency,
                                                           const Project::DependencyGraph& graph)
{
    const auto& targets = dependency.manifest.targets;
    const auto library = std::ranges::find(targets, Project::TargetKind::Library, &Project::Target::kind);
    auto collected = Project::collectSources((project.root / dependency.root).lexically_normal(), { *library });
    if (! collected.has_value()) {
        std::cerr << renderSourceCollectionError(collected.error());
        return std::unexpected(1);
    }
    Project::TargetSources entry = std::move(collected->targets.front());
    if (entry.sources.empty()) {
        std::cerr << renderLibraryWithoutSources(entry.target.name);
        return std::unexpected(1);
    }
    entry.uses = Project::librariesReaching(dependency.manifest.dependencies, graph);
    entry.dependency = Project::DependencyPlacement{ .name = dependency.name,
                                                     .root = dependency.root,
                                                     .standard = dependency.manifest.package.standard,
                                                     .cStandard = dependency.manifest.package.cStandard };
    return entry;
}

/**
 * What scrap.lock holds for @p graph: where each dependency is, in the
 * order of their names.
 */
Project::Lockfile lockfileOf(const Project::DependencyGraph& graph)
{
    Project::Lockfile lockfile;
    for (const Project::ResolvedDependency& dependency : graph.dependencies) {
        lockfile.dependencies.push_back(Project::LockedDependency{ .name = dependency.name, .source = Project::LockedPath{ .path = dependency.root } });
    }
    std::ranges::sort(lockfile.dependencies, {}, &Project::LockedDependency::name);
    return lockfile;
}

}  // anonymous namespace

std::expected<std::vector<Project::TargetSources>, int> withDependencies(const Project::LoadedProject& project, std::vector<Project::TargetSources> targets)
{
    if (const auto locked = Project::loadLockfile(project.root); ! locked.has_value()) {
        std::cerr << renderLockfileError(locked.error());
        return std::unexpected(1);
    }
    const auto graph = Project::resolveDependencyGraph(project.root, project.manifest);
    if (! graph.has_value()) {
        std::cerr << renderDependencyGraphError(graph.error());
        return std::unexpected(1);
    }

    const std::vector<Project::LibraryName> reaching = Project::librariesReaching(project.manifest.dependencies, *graph);
    const std::vector<Project::LibraryName> linked = Project::librariesLinked(*graph);
    for (Project::TargetSources& entry : targets) {
        entry.uses.insert(entry.uses.end(), reaching.begin(), reaching.end());
        if (entry.target.kind == Project::TargetKind::Executable) {
            entry.links.insert(entry.links.end(), linked.begin(), linked.end());
        }
    }
    for (const Project::ResolvedDependency& dependency : graph->dependencies) {
        auto library = libraryTargetOf(project, dependency, *graph);
        if (! library.has_value()) {
            return std::unexpected(library.error());
        }
        targets.push_back(std::move(*library));
    }

    if (const std::error_code stored = Project::storeLockfile(project.root, lockfileOf(*graph)); stored) {
        std::cerr << renderLockfileWriteFailure(stored);
        return std::unexpected(1);
    }
    return targets;
}

}  // namespace scrap::Command
