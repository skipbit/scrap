#pragma once

#include "command/CommandHandler.h"

#include <string_view>

namespace scrap::Command {

/// The option that updates the toolchain in place of the dependencies.
inline constexpr std::string_view ToolchainOption = "toolchain";

/**
 * @brief Handler for "scrap dependency update [<name>...]" and
 *        "scrap dependency update --toolchain".
 *
 * Moves the git dependencies of the project the working directory belongs to
 * to the commits their tags and branches are at now, fetches them, and fixes
 * them in scrap.lock. The names may be those of dependencies of dependencies.
 * The others stay at what scrap.lock fixes. With --toolchain, scrap.lock is
 * moved to the newest installed version of the toolchain scrap.toml names, and
 * the dependencies stay. On any failure scrap.lock is left
 * as it is.
 */
class DependencyUpdateCommandHandler : public CommandHandler {
public:
    /**
     * @brief Update the named dependencies, every git dependency, or the
     *        toolchain.
     *
     * @param ctx Invocation context. Its positionals are the names.
     * @return 0 on success, 1 when it reports a failure, 2 when names are
     *         given with --toolchain.
     */
    [[nodiscard]] int execute(const InvocationContext& ctx) override;
};

}  // namespace scrap::Command
