#pragma once

#include "command/CommandCatalog.h"
#include "command/ParseResult.h"
#include "command/RuntimeEnvironment.h"

namespace scrap::Command {

/**
 * @brief Run the command @p invocation names.
 *
 * @param catalog Commands to look the command up in.
 * @param env The environment the command runs in.
 * @param invocation The command and the options it is given.
 * @return Exit code: the one of the command, or 1 when no command has the
 *   name or the command cannot be run yet.
 */
[[nodiscard]] int dispatch(const CommandCatalog& catalog, const RuntimeEnvironment& env, const CommandInvocation& invocation);

}  // namespace scrap::Command
