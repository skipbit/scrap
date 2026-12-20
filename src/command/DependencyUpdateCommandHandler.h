#pragma once

#include "command/CommandHandler.h"

namespace scrap::Command {

/**
 * @brief Handler for "scrap dependency update [<name>...]".
 *
 * Moves the git dependencies of the project the working directory belongs to
 * to the commits their tags and branches are at now, fetches them, and fixes
 * them in scrap.lock. The names may be those of dependencies of dependencies.
 * The others stay at what scrap.lock fixes. On any failure scrap.lock is left
 * as it is.
 */
class DependencyUpdateCommandHandler : public CommandHandler {
public:
    /**
     * @brief Update the named dependencies, or every git dependency.
     *
     * @param ctx Invocation context. Its positionals are the names.
     * @return 0 on success, 1 when it reports a failure.
     */
    [[nodiscard]] int execute(const InvocationContext& ctx) override;
};

}  // namespace scrap::Command
