#pragma once

#include "command/CommandEntry.h"

#include <string>

namespace scrap::Command {

/**
 * @brief Create the CommandEntry of a group whose commands are added as its
 *        subcommands. Typed without one of them, it is a usage error.
 */
[[nodiscard]] CommandEntry makeCommandGroup(const std::string& name, const std::string& description, const std::string& category);

}  // namespace scrap::Command
