#pragma once

#include "command/CommandCatalog.h"
#include "command/ParseResult.h"

#include <optional>
#include <span>
#include <string>

namespace scrap::Command {

/**
 * @brief The invocation of the external command that @p words call.
 *
 * Only the command knows what its arguments mean, so every word after its
 * name, an option or "--" included, becomes one of them as written.
 *
 * @param catalog Commands to look the name up in.
 * @param words The command line without the program's own name.
 * @return The invocation, or nothing when the first word names no external
 *   command.
 */
[[nodiscard]] std::optional<CommandInvocation> externalInvocation(const CommandCatalog& catalog, std::span<const std::string> words);

}  // namespace scrap::Command
