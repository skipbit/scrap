#pragma once

#include "command/CommandHandler.h"

namespace scrap::Command {

/**
 * @brief Handler for "scrap dependency fetch".
 *
 * Fetches the dependencies of the project the working directory belongs to,
 * as scrap.lock fixes them, and builds nothing. Those scrap.lock does not fix
 * are resolved and added to it, as a build does, unless it is locked. The
 * toolchain scrap.lock fixes is installed when the project names it and it is
 * not installed, whatever SCRAP_TOOLCHAIN says, and the digest of this host
 * that scrap.lock lacks is added to it.
 */
class DependencyFetchCommandHandler : public CommandHandler {
public:
    /**
     * @brief Fetch what the store below the scrap home does not hold.
     *
     * @param ctx Invocation context. Its --locked keeps scrap.lock as it is.
     * @return 0 on success, 1 when it reports a failure.
     */
    [[nodiscard]] int execute(const InvocationContext& ctx) override;
};

}  // namespace scrap::Command
