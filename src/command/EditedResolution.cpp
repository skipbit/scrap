#include "command/EditedResolution.h"

#include "command/DependencyFetch.h"
#include "command/DependencyOptions.h"
#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "project/ProjectLoader.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * The dependency of @p manifest that @p error says has no definition, when the
 * manifest is the one that declares it.
 */
Project::Dependency* withoutDefinition(Project::Manifest& manifest, const Project::DependencyGraphError& error)
{
    const auto* undefined = std::get_if<Project::DependencyWithoutBuild>(&error);
    if (undefined == nullptr || undefined->request.requiredBy != manifest.package.name) {
        return nullptr;
    }
    const auto declared = std::ranges::find(manifest.dependencies, undefined->request.name, &Project::Dependency::name);
    if (declared == manifest.dependencies.end() || declared->definition.has_value()) {
        return nullptr;
    }
    return &*declared;
}

}  // anonymous namespace

std::expected<EditedResolution, Project::DependencyGraphError> resolveEdited(const RuntimeEnvironment& env,
                                                                             const Project::LoadedProject& project,
                                                                             const Project::Lockfile& fixed)
{
    const Project::SourceObtainers obtainers = sourceObtainersFor(env, fixed, DependencyOptions{});
    Project::Manifest manifest = project.manifest;
    std::vector<Project::DependencyRequest> withoutBuild;
    auto graph = Project::resolveDependencyGraph(project.root, manifest, obtainers);
    while (! graph.has_value()) {
        Project::Dependency* dependency = withoutDefinition(manifest, graph.error());
        if (dependency == nullptr) {
            return std::unexpected(std::move(graph.error()));
        }
        withoutBuild.push_back(std::get<Project::DependencyWithoutBuild>(graph.error()).request);
        // An empty definition stands in for the one to be written.
        dependency->definition = Project::LibraryDefinition{};
        graph = Project::resolveDependencyGraph(project.root, manifest, obtainers);
    }
    Project::Lockfile lockfile = Project::lockfileOf(*graph);
    lockfile.toolchain = fixed.toolchain;
    return EditedResolution{ .lockfile = std::move(lockfile), .withoutBuild = std::move(withoutBuild) };
}

}  // namespace scrap::Command
