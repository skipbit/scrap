#pragma once

#include "command/CommandHandler.h"

#include <filesystem>

namespace scrap::Command {

/**
 * @brief Handler for a command found as an executable.
 */
class ExternalCommandHandler : public CommandHandler {
public:
    /**
     * @brief Construct with the executable to run.
     */
    explicit ExternalCommandHandler(std::filesystem::path executable);

    /**
     * @brief Run the executable in place of scrap.
     *
     * @param ctx Invocation context. Its trailing arguments are passed on.
     * @return 1, with the reason reported, when the executable cannot be
     *   started. It returns only then.
     */
    [[nodiscard]] int execute(const InvocationContext& ctx) override;

private:
    std::filesystem::path _executable;
};

}  // namespace scrap::Command
