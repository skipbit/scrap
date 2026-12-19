#pragma once

#include "project/DependencyGraph.h"
#include "project/Manifest.h"
#include "project/SourceCollector.h"

#include <filesystem>
#include <optional>
#include <vector>

namespace scrap::Project {

/**
 * @brief The library of a dependency, as the targets of a build name it.
 *
 * @param dependency A dependency of the graph, which builds one library.
 */
[[nodiscard]] LibraryName libraryOf(const ResolvedDependency& dependency);

/**
 * @brief The libraries of the graph whose public settings reach the targets
 *        of a project.
 *
 * Each dependency the project declares reaches it, followed by those that
 * dependency declares with public = true, and theirs in turn. A library
 * reached twice is listed where it is first reached.
 *
 * @param dependencies What the manifest of the project declares.
 * @param graph The graph of the project these belong to.
 * @return The libraries, in the order their settings go on a command line.
 */
[[nodiscard]] std::vector<LibraryName> librariesReaching(const std::vector<Dependency>& dependencies, const DependencyGraph& graph);

/**
 * @brief The libraries of the graph an executable of the project links.
 *
 * Every library of the graph is linked, each before the libraries it uses,
 * so a linker that reads each archive once resolves what it needs.
 *
 * @param graph The graph of the project.
 */
[[nodiscard]] std::vector<LibraryName> librariesLinked(const DependencyGraph& graph);

/**
 * @brief The targets of a project with the libraries of the graph they use
 *        and link.
 *
 * The libraries reaching the project are appended to what every target uses,
 * and the libraries linked are appended to what every executable links.
 *
 * @param targets The targets of the project with their sources.
 * @param dependencies What the manifest of the project declares.
 * @param graph The graph of the project.
 */
[[nodiscard]] std::vector<TargetSources> withLibrariesOfDependencies(std::vector<TargetSources> targets, const std::vector<Dependency>& dependencies, const DependencyGraph& graph);

/**
 * @brief The library target of a dependency built from its definition, with
 *        the sources the definition lists, each once, normalized and
 *        sorted.
 *
 * @param library The library the definition describes.
 * @param sources The sources the definition lists, relative to the root of the
 *                dependency.
 */
[[nodiscard]] TargetSources definedLibraryTarget(const Target& library, const std::vector<std::filesystem::path>& sources);

/**
 * @brief The root of the fetched dependency whose files those of
 *        @p dependency are among: its own, or that of the one that holds it.
 *
 * @param dependency A dependency of the graph.
 * @param graph The graph it belongs to.
 * @return The root, or nothing for a directory of this machine.
 */
[[nodiscard]] std::optional<std::filesystem::path> fetchedRootOf(const ResolvedDependency& dependency, const DependencyGraph& graph);

/**
 * @brief The library target of @p dependency, placed where the dependency
 *        is and using the libraries its own dependencies reach.
 *
 * @param dependency A dependency of the graph.
 * @param graph The graph it belongs to.
 * @param collected The library of the dependency with its sources.
 */
[[nodiscard]] TargetSources finishLibraryTarget(const ResolvedDependency& dependency, const DependencyGraph& graph, TargetSources collected);

}  // namespace scrap::Project
