#pragma once

#include "command/CommandHandler.h"

namespace scrap::Command {

/**
 * @brief Handler for "scrap dependency remove".
 *
 * Takes a dependency out of scrap.toml of the project the working directory
 * belongs to, and out of scrap.lock unless another dependency uses it. Those
 * left are resolved before either file is written, and a failure leaves both
 * as they were.
 */
class DependencyRemoveCommandHandler : public CommandHandler {
public:
    /**
     * @brief Remove the dependency.
     *
     * @param ctx Invocation context. Its positional is the name of the
     *            dependency.
     * @return 0 on success, 1 when it reports a failure.
     */
    [[nodiscard]] int execute(const InvocationContext& ctx) override;
};

}  // namespace scrap::Command
