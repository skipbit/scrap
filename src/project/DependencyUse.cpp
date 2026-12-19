#include "project/DependencyUse.h"

#include "project/DependencyGraph.h"
#include "project/Manifest.h"
#include "project/SourceCollector.h"

#include <algorithm>
#include <filesystem>
#include <optional>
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
    return LibraryName{ .dependency = dependency.name, .target = dependency.library.name };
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
        for (const Dependency& forwarded : std::views::reverse(resolved->dependencies)) {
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

std::vector<TargetSources> withLibrariesOfDependencies(std::vector<TargetSources> targets, const std::vector<Dependency>& dependencies, const DependencyGraph& graph)
{
    const std::vector<LibraryName> reaching = librariesReaching(dependencies, graph);
    const std::vector<LibraryName> linked = librariesLinked(graph);
    for (TargetSources& entry : targets) {
        entry.uses.insert(entry.uses.end(), reaching.begin(), reaching.end());
        if (entry.target.kind == TargetKind::Executable) {
            entry.links.insert(entry.links.end(), linked.begin(), linked.end());
        }
    }
    return targets;
}

TargetSources definedLibraryTarget(const Target& library, const std::vector<std::filesystem::path>& sources)
{
    TargetSources entry{ .target = library, .sources = {}, .uses = {}, .links = {}, .dependency = std::nullopt, .prebuiltLibraries = {} };
    for (const std::filesystem::path& source : sources) {
        entry.sources.push_back(source.lexically_normal());
    }
    std::ranges::sort(entry.sources);
    const auto repeated = std::ranges::unique(entry.sources);
    entry.sources.erase(repeated.begin(), repeated.end());
    return entry;
}

std::optional<std::filesystem::path> fetchedRootOf(const ResolvedDependency& dependency, const DependencyGraph& graph)
{
    if (dependency.fetched.has_value()) {
        return dependency.root;
    }
    const ResolvedDependency* const owner = dependency.partOf.has_value() ? dependencyNamed(graph, *dependency.partOf) : nullptr;
    return (owner != nullptr) ? std::optional{ owner->root } : std::nullopt;
}

TargetSources finishLibraryTarget(const ResolvedDependency& dependency, const DependencyGraph& graph, TargetSources collected)
{
    collected.uses = librariesReaching(dependency.dependencies, graph);
    collected.dependency = DependencyPlacement{ .name = dependency.name,
                                                .root = dependency.root,
                                                .standard = dependency.standard,
                                                .cStandard = dependency.cStandard,
                                                .takesStandardsOfDeclarer = dependency.takesStandardsOfDeclarer,
                                                .isFetched = fetchedRootOf(dependency, graph).has_value() };
    return collected;
}

}  // namespace scrap::Project
