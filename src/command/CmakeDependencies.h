#pragma once

#include "command/ProjectCompiles.h"
#include "project/ProjectLoader.h"

#include <expected>  // IWYU pragma: keep

namespace scrap::Command {

struct RuntimeEnvironment;

/**
 * @brief Have CMake build and install the dependencies of @p compiles that
 *        it builds, and give their targets the libraries they are linked as.
 *
 * CMake, and Ninja or else Make, are those on PATH. CMake is named on
 * standard error and its version recorded. A fetched dependency that is
 * installed already is left as it is. Each failure is reported on standard
 * error with the next step. Without such a dependency nothing is done.
 *
 * @param env The environment the command runs in.
 * @param project The project being built.
 * @param compiles What planProjectCompiles() planned for it.
 * @param parallelism How many programs one build runs at once.
 * @param offline Whether what a dependency fetches with FetchContent is kept
 *                from the network.
 * @return Nothing, or the exit code of the failure it reported (1).
 */
[[nodiscard]] std::expected<void, int> buildCmakeDependencies(const RuntimeEnvironment& env,
                                                              const Project::LoadedProject& project,
                                                              ProjectCompiles& compiles,
                                                              unsigned parallelism,
                                                              bool offline);

}  // namespace scrap::Command
