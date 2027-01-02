#pragma once

#include "command/CommandHandler.h"

#include <string_view>

namespace scrap::Command {

/// The flag that asks for the result as JSON.
inline constexpr std::string_view JsonOption = "json";

/**
 * @brief Handler for "scrap mold check [<path>] [--json]".
 *
 * Checks the mold the path names, or every mold of the channel in the
 * directory it names, the working directory when no path is given. Errors go
 * to standard error, or with --json the whole result to standard output.
 */
class MoldCheckCommandHandler : public CommandHandler {
public:
    /**
     * @brief Check the molds and report what is wrong with them.
     *
     * @return 0 when nothing is wrong, 1 otherwise.
     */
    [[nodiscard]] int execute(const InvocationContext& ctx) override;
};

}  // namespace scrap::Command
