#pragma once

#include "command/Diagnostic.h"
#include "toolchain/GlobalConfigFile.h"
#include "toolchain/InstalledToolchain.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace scrap::Command {

/**
 * @brief Report @p text, given on the command line, as no specifier, for
 *        @p reason.
 */
[[nodiscard]] Diagnostic describeNotASpecifier(std::string_view text, std::string_view reason);

/**
 * @brief Report @p text, given to install, as no specifier, for @p reason.
 */
[[nodiscard]] Diagnostic describeNotInstallable(std::string_view text, std::string_view reason);

/**
 * @brief Report SCRAP_TOOLCHAIN, holding @p value, as no specifier, for
 *        @p reason.
 */
[[nodiscard]] std::string renderToolchainVariableNotASpecifier(std::string_view value, std::string_view reason);

/**
 * @brief Report that no toolchain @p specifier names is installed, with the
 *        command that installs it.
 */
[[nodiscard]] Diagnostic describeNotInstalled(std::string_view specifier);

/**
 * @brief Report that the installed toolchain @p specifier names cannot be
 *        used, for the reason @p fault gives, with the command that installs
 *        it again, or a hint to check permissions when looking at a path it
 *        needs was refused.
 */
[[nodiscard]] Diagnostic describeUnusableInstalled(std::string_view specifier, const Toolchain::UnusableInstalled& fault);

/**
 * @brief Warn that an installed toolchain cannot be used, for the reason
 *        @p fault gives, ahead of the report of why none can be installed in
 *        its place.
 */
[[nodiscard]] std::string renderUnusableInstalledWarning(const Toolchain::UnusableInstalled& fault);

/**
 * @brief Report that the installed toolchain @p specifier names records no C
 *        compiler, for @p reason, with the two ways to build C.
 *
 * An earlier scrap recorded none, and installing again records one. An index
 * may name none, and the compilers of the system can build C instead.
 */
[[nodiscard]] std::string renderNoCCompilerRecorded(std::string_view specifier, std::string_view reason);

/**
 * @brief Report that the installed toolchain @p name records no digest for
 *        scrap.lock to fix.
 */
[[nodiscard]] Diagnostic describeNoDigestRecorded(std::string_view name);

/**
 * @brief Report that the installed toolchain @p name is another build than
 *        the one scrap.lock fixes.
 *
 * @param name The toolchain, as <family>@<version>.
 * @param installed The digest of the installed one.
 * @param locked The digest scrap.lock holds.
 * @param canBeInstalled Whether the saved copy of the index lists the one
 *                       scrap.lock fixes.
 */
[[nodiscard]] Diagnostic describeNotTheLockedBuild(std::string_view name, std::string_view installed, std::string_view locked, bool canBeInstalled);

/**
 * @brief Report that the toolchain @p name scrap.lock fixes is not installed,
 *        and --offline keeps it from being installed.
 */
[[nodiscard]] std::string renderFixedNeedsNetwork(std::string_view name);

/**
 * @brief Report that the toolchain index lists another build of @p name than
 *        the one scrap.lock fixes, so it is not installed.
 *
 * @param name The toolchain, as <family>@<version>.
 * @param listed The digest the index lists for this host.
 * @param locked The digest scrap.lock holds for this host.
 */
[[nodiscard]] std::string renderIndexNotTheLockedBuild(std::string_view name, std::string_view listed, std::string_view locked);

/**
 * @brief Where a toolchain was named, so a report says where to name
 *        another.
 */
enum class ToolchainNamedIn : std::uint8_t {
    CommandLine,   ///< The argument of a command.
    Variable,      ///< SCRAP_TOOLCHAIN.
    Project,       ///< The project's [toolchain] name.
    GlobalDefault  ///< The global default.
};

/**
 * @brief Report that no toolchain is built for the host scrap runs on, to a
 *        command that does not choose what builds use.
 */
[[nodiscard]] Diagnostic describeNoToolchainForHost();

/**
 * @brief Report that no toolchain is built for the host scrap runs on, with
 *        how to choose the system's compiler where the toolchain was named
 *        (@p namedIn).
 */
[[nodiscard]] Diagnostic describeNoToolchainForHost(ToolchainNamedIn namedIn);

/**
 * @brief Report that there is no directory to keep toolchains in.
 */
[[nodiscard]] Diagnostic describeNoScrapHome();

/**
 * @brief Report why the global default toolchain in @p file cannot be read
 *        or written.
 */
[[nodiscard]] std::string renderGlobalConfigFileError(const std::filesystem::path& file, const Toolchain::GlobalConfigFileError& error);

/**
 * @brief Report why no installed toolchain can be used for @p specifier,
 *        as the user wrote it where @p namedIn says.
 */
[[nodiscard]] Diagnostic describeInstalledToolchainFault(std::string_view specifier, ToolchainNamedIn namedIn, const Toolchain::InstalledToolchainFault& fault);

/**
 * @brief Report a directory of installed toolchains that cannot be listed.
 */
[[nodiscard]] Diagnostic describeCannotListToolchains(const Toolchain::CannotListToolchains& fault);

/**
 * @brief Report that the global default @p name is unselected, so no
 *        toolchain is selected globally.
 */
[[nodiscard]] std::string renderUnselected(std::string_view name);

/**
 * @brief Report a system with no C++ compiler, and what to do next.
 */
[[nodiscard]] std::string renderNoCompilerFound();

/**
 * @brief Report a compiler the environment asked for and cannot be run.
 *
 * @param requested The value CXX gave.
 */
[[nodiscard]] std::string renderUnusableCompilerRequest(std::string_view requested);

/**
 * @brief Report a system with no C compiler for a build with C sources, and
 *        what to do next.
 */
[[nodiscard]] std::string renderNoCCompilerFound();

/**
 * @brief Report a C compiler the environment asked for and cannot be run.
 *
 * @param requested The value CC gave.
 */
[[nodiscard]] std::string renderUnusableCCompilerRequest(std::string_view requested);

/**
 * @brief Report a system without a C++ compiler where nothing chose a
 *        toolchain, with how to select one of those installed, such as
 *        @p example.
 */
[[nodiscard]] std::string renderNoCompilerWithInstalled(std::string_view example);

/**
 * @brief Report a system without a C compiler for a build with C sources
 *        where nothing chose a toolchain, with how to select one of those
 *        installed, such as @p example.
 */
[[nodiscard]] std::string renderNoCCompilerWithInstalled(std::string_view example);

/**
 * @brief The error lines @p rendered as a warning, for what a command goes
 *        on without.
 */
[[nodiscard]] std::string asWarning(std::string rendered);

}  // namespace scrap::Command
