#include "project/DependencyUse.h"

#include "project/DependencyGraph.h"
#include "project/Manifest.h"
#include "project/SourceCollector.h"

#include <algorithm>
#include <ranges>
#include <string>
#include <vector>

namespace scrap::Project {

namespace {

/**
 * The dependency of @p graph named @p name, or nothing when it has none.
 */
const ResolvedDependency* dependencyNamed(const DependencyGraph& graph, const std::string& name)
{
    const auto found = std::ranges::find(graph.dependencies, name, &ResolvedDependency::name);
    return (found != graph.dependencies.end()) ? &*found : nullptr;
}

}  // anonymous namespace

LibraryName libraryOf(const ResolvedDependency& dependency)
{
    const auto library = std::ranges::find(dependency.manifest.targets, TargetKind::Library, &Target::kind);
    return LibraryName{ .dependency = dependency.name, .target = (library != dependency.manifest.targets.end()) ? library->name : std::string{} };
}

std::vector<LibraryName> librariesReaching(const std::vector<Dependency>& dependencies, const DependencyGraph& graph)
{
    std::vector<LibraryName> reached;
    std::vector<const Dependency*> pending;
    for (const Dependency& dependency : std::views::reverse(dependencies)) {
        pending.push_back(&dependency);
    }
    while (! pending.empty()) {
        const Dependency* const next = pending.back();
        pending.pop_back();
        const ResolvedDependency* const resolved = dependencyNamed(graph, next->name);
        if ((resolved == nullptr) || std::ranges::contains(reached, libraryOf(*resolved))) {
            continue;
        }
        reached.push_back(libraryOf(*resolved));
        for (const Dependency& forwarded : std::views::reverse(resolved->manifest.dependencies)) {
            if (forwarded.forwardsPublicSettings) {
                pending.push_back(&forwarded);
            }
        }
    }
    return reached;
}

std::vector<LibraryName> librariesLinked(const DependencyGraph& graph)
{
    std::vector<LibraryName> linked;
    linked.reserve(graph.dependencies.size());
    for (const ResolvedDependency& dependency : std::views::reverse(graph.dependencies)) {
        linked.push_back(libraryOf(dependency));
    }
    return linked;
}

}  // namespace scrap::Project
