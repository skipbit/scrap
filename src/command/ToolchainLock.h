#pragma once

#include "command/CompilerChoice.h"
#include "command/RuntimeEnvironment.h"
#include "project/Lockfile.h"

#include <expected>
#include <map>
#include <optional>
#include <string>

namespace scrap::Command {

/// The digests of a toolchain archive by OS and architecture, such as linux-x86_64.
using DigestsByHost = std::map<std::string, std::string>;

/**
 * @brief @p integrity, a digest or a SHA-256, as a digest; nothing when it is
 *        neither.
 */
[[nodiscard]] std::optional<std::string> integrityDigest(const std::string& integrity);

/**
 * @brief The digest @p toolchain fixes for the host @p hostName, or nothing
 *        when it fixes none for it.
 */
[[nodiscard]] std::optional<std::string> digestForHost(const Project::LockedToolchain& toolchain, const std::string& hostName);

/**
 * @brief The toolchain @p name as scrap.lock first fixes it: the digests of
 *        @p indexDigests, with @p installedDigest for @p hostName in place of
 *        the one the index has for it.
 */
[[nodiscard]] Project::LockedToolchain firstLock(std::string name, DigestsByHost indexDigests, const std::string& hostName, const std::string& installedDigest);

/**
 * @brief @p fixed as scrap.lock goes on to fix it with the installed build,
 *        which only gains the digest for @p hostName when it has none.
 *
 * @return The toolchain, or the digest @p fixed holds for @p hostName when it
 *         is not @p installedDigest.
 */
[[nodiscard]] std::expected<Project::LockedToolchain, std::string> keptLock(const Project::LockedToolchain& fixed,
                                                                            const std::string& hostName,
                                                                            const std::string& installedDigest);

/**
 * @brief @p newest, as firstLock() makes it, with the digests @p fixed holds
 *        for the hosts it has none for, when both are of one version.
 *
 * Those of @p fixed are left out when it holds another digest for
 * @p hostName, since they are of another build then.
 */
[[nodiscard]] Project::LockedToolchain movedLock(Project::LockedToolchain newest, const Project::LockedToolchain& fixed, const std::string& hostName);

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
 * @brief Why the toolchain @p installed cannot be taken for the build
 *        @p fixed, which names it, fixes for this host.
 *
 * @param env The environment of the command.
 * @param fixed The toolchain scrap.lock holds.
 * @param installed The installed toolchain.
 * @return The error and hint lines for one whose digest is not recorded, or
 *         is not the one fixed; nothing when it is that build, or @p fixed
 *         holds no digest for this host.
 */
[[nodiscard]] std::optional<std::string> whyNotTheFixedBuild(const RuntimeEnvironment& env, const Project::LockedToolchain& fixed, const ToolchainInUse& installed);

/**
 * @brief The toolchain scrap.lock is to hold once the project moves on to the
 *        newest installed version @p named, its [toolchain] name, names.
 *
 * SCRAP_TOOLCHAIN is passed over, and nothing is fetched or installed. The
 * digests for other OSes and architectures come from the saved copy of the
 * index. Those of @p fixed that the copy lacks are kept for the same version,
 * unless @p fixed holds another build of it for this host.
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
