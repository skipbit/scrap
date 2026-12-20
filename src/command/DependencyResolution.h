#pragma once

#include "command/DependencyOptions.h"
#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/ProjectLoader.h"

#include <expected>  // IWYU pragma: keep

namespace scrap::Command {

/**
 * @brief The dependencies of a project, each in its place.
 */
struct DependencyResolution {
    Project::DependencyGraph graph;
    Project::Lockfile lockfile;  ///< What scrap.lock holds for the graph, with the toolchain it held.
};

/**
 * @brief What scrap.lock of @p project holds, nothing fixed when there is
 *        none, or the exit code (1) of the failure reported on standard error.
 */
[[nodiscard]] std::expected<Project::Lockfile, int> readLockfile(const Project::LoadedProject& project);

/**
 * @brief Resolve the graph of the dependencies of a project, fetching those
 *        the store below the scrap home does not hold.
 *
 * scrap.lock is left as it is.
 *
 * @param env The environment of the command.
 * @param project The project whose dependencies they are.
 * @param fixed The commits and hashes to keep to.
 * @param options What obtaining the dependencies may not do. When the
 *                lockfile is locked, a resolution that differs from @p fixed
 *                is a failure.
 * @return The resolution, or the exit code (1) of the failure reported on
 *         standard error.
 */
[[nodiscard]] std::expected<DependencyResolution, int> resolveDependencies(const RuntimeEnvironment& env,
                                                                           const Project::LoadedProject& project,
                                                                           const Project::Lockfile& fixed,
                                                                           const DependencyOptions& options);

/**
 * @brief Report on standard error that @p lockfile differs from what
 *        scrap.lock held @p before, when @p options has it locked.
 *
 * @return Nothing when the command may go on, or the exit code (1).
 */
[[nodiscard]] std::expected<void, int> checkLocked(const Project::Lockfile& before, const Project::Lockfile& lockfile, const DependencyOptions& options);

/**
 * @brief Write @p lockfile as scrap.lock of @p project, unless @p options has
 *        it locked or it fixes what the file did when it was read.
 *
 * A file that another command has changed since it was read is left as it is,
 * which is a failure unless it fixes the same as @p lockfile.
 *
 * @param project The project whose scrap.lock it is.
 * @param before What readLockfile() returned before resolving.
 * @param lockfile What the file is to hold.
 * @param options How the dependencies were obtained.
 * @return Nothing, or the exit code (1) of the failure reported on standard
 *         error.
 */
[[nodiscard]] std::expected<void, int> writeLockfile(const Project::LoadedProject& project,
                                                     const Project::Lockfile& before,
                                                     const Project::Lockfile& lockfile,
                                                     const DependencyOptions& options);

}  // namespace scrap::Command
