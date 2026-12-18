#pragma once

#include "command/DependencyOptions.h"
#include "command/RuntimeEnvironment.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"

#include <expected>  // IWYU pragma: keep
#include <vector>

namespace scrap::Command {

/**
 * @brief The targets of a project with those its dependencies add, reporting
 *        on standard error what keeps the dependencies from being built.
 *
 * Reads scrap.lock, so one this version cannot read stops the build, and
 * resolves the graph of dependencies, fetching those fetched into the store
 * below the scrap home at the hashes it fixes. Each target of the project then uses
 * the libraries whose public settings reach it, and each executable links
 * every library of the graph. The library of each dependency follows the
 * targets of the project, built from its own sources at its own place.
 * scrap.lock is then written with where each dependency is, or, when it is
 * locked, reported if that differs from what it holds.
 *
 * @param env The environment of the command.
 * @param project The project being built.
 * @param targets The targets of the project with their sources.
 * @param options What obtaining the dependencies may not do.
 * @return The targets of the build, or the exit code of the failure it
 *         reported (1).
 */
[[nodiscard]] std::expected<std::vector<Project::TargetSources>, int> withDependencies(const RuntimeEnvironment& env,
                                                                                       const Project::LoadedProject& project,
                                                                                       std::vector<Project::TargetSources> targets,
                                                                                       const DependencyOptions& options);

}  // namespace scrap::Command
