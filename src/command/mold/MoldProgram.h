#pragma once

#include "command/RuntimeEnvironment.h"

#include <span>

namespace scrap::Command {

/**
 * @brief Run scrap-mold, which scrap runs as "scrap mold", with the arguments
 *        in @p argv after the name of the program.
 *
 * Its commands are those of a group named mold, so that its help and its
 * messages name them as they are typed to scrap. --version tells its version,
 * and --scrap-metadata the line that scrap --help lists it with.
 *
 * @return The exit code.
 */
[[nodiscard]] int runMoldProgram(std::span<const char* const> argv, const RuntimeEnvironment& env);

}  // namespace scrap::Command
