#pragma once

#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/ProjectLoader.h"

#include <expected>  // IWYU pragma: keep
#include <vector>

namespace scrap::Command {

/**
 * @brief The dependencies of a project whose manifest is being edited.
 */
struct EditedResolution {
    Project::Lockfile lockfile;  ///< What scrap.lock is to hold for them, with the toolchain it held.
    /// Those that @p project declares and nothing says how to build yet.
    std::vector<Project::DependencyRequest> withoutBuild;
};

/**
 * @brief Resolve the dependencies of @p project to write them in scrap.lock,
 *        fetching those the store below the scrap home does not hold.
 *
 * A dependency the project declares may have no definition yet, as it is
 * written by hand once the dependency is declared. It settles nothing that
 * scrap.lock holds.
 *
 * @param env The environment of the command.
 * @param project The project, with its manifest as edited.
 * @param fixed The commits and hashes to keep to.
 * @return The resolution, or the first failure.
 */
[[nodiscard]] std::expected<EditedResolution, Project::DependencyGraphError> resolveEdited(const RuntimeEnvironment& env,
                                                                                           const Project::LoadedProject& project,
                                                                                           const Project::Lockfile& fixed);

}  // namespace scrap::Command
