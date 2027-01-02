#pragma once

#include "command/CommandCatalog.h"
#include "command/HelpRenderer.h"
#include "command/RuntimeEnvironment.h"

#include <span>
#include <string>

namespace scrap::Command {

/**
 * @brief Answer a request for help, from `scrap help` or from `--help`.
 *
 * Writes the global help without a target, and the usage of the command it
 * names otherwise: its first word names a top-level command and each next
 * word one of the commands below the last. A target that names no command,
 * including an empty name, is a usage error: it is reported on standard
 * error, as the words typed, with the command to run next.
 *
 * The help of an external command is its own: the command is run with the
 * words after its name and --help, whatever they are. Only the global help
 * asks the external commands for their descriptions.
 *
 * @param renderer Renders the help text.
 * @param catalog Commands to look the target up in.
 * @param env The environment an external command runs in.
 * @param target Words naming the command to show; none for the global help.
 * @return Exit code: 0 when help was written, 2 on a usage error, or the one
 *   of the external command.
 */
[[nodiscard]] int showHelp(const HelpRenderer& renderer, const CommandCatalog& catalog, const RuntimeEnvironment& env, std::span<const std::string> target);

}  // namespace scrap::Command
