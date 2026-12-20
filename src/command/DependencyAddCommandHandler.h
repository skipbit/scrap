#pragma once

#include "command/CommandHandler.h"

namespace scrap::Command {

/**
 * @brief Handler for "scrap dependency add".
 *
 * Declares a dependency in scrap.toml of the project the working directory
 * belongs to, and adds it to scrap.lock. The dependency is fetched, and every
 * one of the project resolved, before either file is written, and a failure
 * leaves both as they were. A URL dependency is declared with the SHA-256 of
 * its archive.
 *
 * A dependency that nothing says how to build is declared as a table, which
 * the one that defines its build can follow.
 */
class DependencyAddCommandHandler : public CommandHandler {
public:
    /**
     * @brief Add the dependency.
     *
     * @param ctx Invocation context. Its positional is the name of the
     *            dependency, and its options say where it comes from.
     * @return 0 on success, 1 when it reports a failure, 2 when the options
     *         name no source or more than one.
     */
    [[nodiscard]] int execute(const InvocationContext& ctx) override;
};

}  // namespace scrap::Command
