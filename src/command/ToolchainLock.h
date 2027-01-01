#pragma once

#include "command/CompilerChoice.h"
#include "command/Diagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "project/Lockfile.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/InstalledToolchain.h"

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
 * @brief @p toolchain with @p digest as the one of the host @p hostName.
 */
[[nodiscard]] Project::LockedToolchain withDigest(Project::LockedToolchain toolchain, const std::string& hostName, const std::string& digest);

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
 * @return The toolchain, or what to report of an installed toolchain whose
 *         digest is not recorded, or is not the one fixed.
 */
[[nodiscard]] std::expected<std::optional<Project::LockedToolchain>, Diagnostic> toolchainToLock(const RuntimeEnvironment& env,
                                                                                                 const std::optional<Project::LockedToolchain>& fixed,
                                                                                                 const ChosenCompiler& chosen);

/**
 * @brief The digest the record of the install of @p toolchain holds, or what
 *        to report of one that records none.
 */
[[nodiscard]] std::expected<std::string, Diagnostic> recordedDigest(const ToolchainInUse& toolchain);

/**
 * @brief @p fixed as scrap.lock is to hold it when the installed build of the
 *        toolchain @p name, whose digest is @p digest, is used.
 *
 * @param env The environment of the command.
 * @param host The host the toolchain is installed for.
 * @param fixed The toolchain scrap.lock holds.
 * @param name The installed toolchain.
 * @param digest The digest of the installed build.
 * @return @p fixed with @p digest as the one of @p host, or what to report of
 *         a build that is another than the one @p fixed fixes for @p host.
 */
[[nodiscard]] std::expected<Project::LockedToolchain, Diagnostic> fixedWithInstalledBuild(const RuntimeEnvironment& env,
                                                                                          const Toolchain::HostEnvironment& host,
                                                                                          const Project::LockedToolchain& fixed,
                                                                                          const Toolchain::InstalledName& name,
                                                                                          const std::string& digest);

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
 * @return The toolchain, or what to report of one that is not installed or
 *         records no digest.
 */
[[nodiscard]] std::expected<Project::LockedToolchain, Diagnostic> newestToolchainToLock(const RuntimeEnvironment& env,
                                                                                        const std::string& named,
                                                                                        const std::optional<Project::LockedToolchain>& fixed);

}  // namespace scrap::Command
