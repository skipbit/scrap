#pragma once

#include "command/CompilerChoice.h"
#include "command/RuntimeEnvironment.h"
#include "project/Lockfile.h"

#include <expected>
#include <optional>
#include <string>

namespace scrap::Command {

/**
 * @brief The toolchain scrap.lock is to hold after a build with @p chosen.
 *
 * It is the one the project names, so there is none when the project names
 * none, and @p fixed stays as it is while SCRAP_TOOLCHAIN names another. A
 * version not fixed before is fixed with the digest the installed one was
 * checked by, and those the saved copy of the index has for other OSes and
 * architectures; nothing is fetched. A version fixed before only gains the
 * digest for this host, when it has none.
 *
 * @param env The environment of the command.
 * @param fixed The toolchain scrap.lock holds, if any.
 * @param chosen The compiler the build uses.
 * @return The toolchain, or the error and hint lines for an installed
 *         toolchain whose digest is not recorded, or is not the one fixed.
 */
[[nodiscard]] std::expected<std::optional<Project::LockedToolchain>, std::string> toolchainToLock(const RuntimeEnvironment& env,
                                                                                                  const std::optional<Project::LockedToolchain>& fixed,
                                                                                                  const ChosenCompiler& chosen);

/**
 * @brief The toolchain scrap.lock is to hold once the project moves on to the
 *        newest installed version @p named, its [toolchain] name, names.
 *
 * SCRAP_TOOLCHAIN is passed over, and nothing is fetched or installed. The
 * digests for other OSes and architectures come from the saved copy of the
 * index. Those of @p fixed that the copy lacks are kept as long as the
 * installed build is the one fixed.
 *
 * @param env The environment of the command.
 * @param named The [toolchain] name.
 * @param fixed The toolchain scrap.lock holds, if any.
 * @return The toolchain, or the error and hint lines for one that is not
 *         installed or records no digest.
 */
[[nodiscard]] std::expected<Project::LockedToolchain, std::string> newestToolchainToLock(const RuntimeEnvironment& env,
                                                                                         const std::string& named,
                                                                                         const std::optional<Project::LockedToolchain>& fixed);

}  // namespace scrap::Command
