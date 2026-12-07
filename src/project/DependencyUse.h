#pragma once

#include "project/DependencyGraph.h"
#include "project/Manifest.h"
#include "project/SourceCollector.h"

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

}  // namespace scrap::Project
