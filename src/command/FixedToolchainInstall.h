#pragma once

#include "command/DependencyOptions.h"
#include "command/RuntimeEnvironment.h"
#include "project/Lockfile.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace scrap::Command {

/** Whether SCRAP_TOOLCHAIN takes part in choosing the toolchain to install. */
enum class ToolchainVariable : std::uint8_t {
    Followed,   ///< SCRAP_TOOLCHAIN is honoured, as a build does.
    PassedOver  ///< SCRAP_TOOLCHAIN is ignored.
};

/**
 * @brief When the toolchain scrap.lock fixes came to this machine.
 */
enum class ToolchainArrival : std::uint8_t {
    Earlier,  ///< It was installed already.
    Now       ///< It has just been installed.
};

/**
 * @brief The toolchain scrap.lock fixes, installed on this machine.
 */
struct InstalledFixedToolchain {
    Project::LockedToolchain toolchain;  ///< What scrap.lock is to hold of it, the digest for this host included.
    ToolchainArrival arrival;            ///< When it was installed.
};

/**
 * @brief Install the toolchain @p fixed holds when the build is to use it and
 *        it is not installed, as scrap build does before it chooses the
 *        compiler.
 *
 * The build uses it while @p named, the [toolchain] name of the project,
 * names that version and, when @p variable is ToolchainVariable::Followed,
 * SCRAP_TOOLCHAIN names no other. That version alone is installed from the
 * toolchain index, fetched again, once the digest the index lists for this
 * host is the one @p fixed holds, or @p fixed holds none for it. The global
 * default stays as it is. One that is installed and cannot be used, or is not
 * the build @p fixed holds, is a failure. Each step and each failure is
 * reported on standard error; what keeps the toolchain from being used
 * otherwise is left to the choice of the compiler to report.
 *
 * @param env The environment of the command.
 * @param variable Whether SCRAP_TOOLCHAIN is followed or passed over.
 * @param named The [toolchain] name of the project, when it has one.
 * @param fixed What scrap.lock holds.
 * @param options What obtaining may not do: with --offline nothing is
 *                installed, and with --locked one whose digest scrap.lock
 *                lacks is not installed.
 * @return The toolchain, installed now or earlier; nothing when the build is
 *         not to use it; or the exit code of the failure reported (1). One
 *         installed earlier may hold a digest scrap.lock lacks, which the
 *         caller checks against --locked.
 */
[[nodiscard]] std::expected<std::optional<InstalledFixedToolchain>, int> installFixedToolchain(const RuntimeEnvironment& env,
                                                                                               ToolchainVariable variable,
                                                                                               const std::optional<std::string>& named,
                                                                                               const Project::Lockfile& fixed,
                                                                                               const DependencyOptions& options);

}  // namespace scrap::Command
