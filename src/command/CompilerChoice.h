#pragma once

#include "command/RuntimeEnvironment.h"
#include "command/ToolchainNaming.h"
#include "toolchain/InstalledToolchain.h"
#include "toolchain/ToolchainArguments.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace scrap::Command {

/**
 * @brief Whether a build has C sources, and so needs a C compiler besides the
 *        C++ one.
 */
enum class CSources : std::uint8_t {
    Absent,
    Present
};

/**
 * @brief The installed toolchain a compiler is of.
 */
struct ToolchainInUse {
    Toolchain::InstalledName name;
    std::optional<std::string> integrity;  ///< The digest or SHA-256 the index gave for it, when recorded.
};

/**
 * @brief The compiler a build uses, and where it came from.
 */
struct ChosenCompiler {
    std::filesystem::path compiler;                                ///< The program to run, as an absolute path.
    std::vector<std::filesystem::path> runtimeLibraryDirectories;  ///< Where its runtime libraries are; none for the system's compiler.
    Toolchain::ToolchainArguments arguments;                       ///< What it is given to compile and link; none for the system's compiler.
    std::optional<ToolchainInUse> toolchain;                       ///< The toolchain scrap installed that it is of; none for the system's compiler.
    std::optional<ChoiceSource> source;                            ///< Where the toolchain, or system, was named; nothing when nothing named one.
    std::string announcement;                                      ///< The line naming it, then any warning of its status, each ending in a newline.
    std::optional<std::filesystem::path> cCompiler;                ///< The C compiler, absolute, for a build with C sources.
};

/**
 * @brief Choose the compiler a build of a project uses.
 *
 * The first of these that names a toolchain is used: SCRAP_TOOLCHAIN,
 * @p project, then the global default. A specifier is matched against the
 * installed toolchains alone, as the newest one it names, and the version
 * scrap.lock fixes for the project is used as it is; one that is not
 * installed is an error, never installed in passing. system, or nothing named
 * at all, finds the compiler the system provides, reading CXX; an installed
 * toolchain is never chosen in its place.
 *
 * The global default is read only when nothing before it names a
 * toolchain, so a config.toml that cannot be read stops only a build that
 * would use it.
 *
 * A build with C sources also needs a C compiler: the one the installed
 * toolchain records, or the one the system provides, reading CC, which is
 * named on a line of its own. A toolchain whose record names none is
 * reported with both ways to build C: installing it again, and the
 * compilers of the system.
 *
 * @return The compiler, or the error and hint lines to report.
 */
[[nodiscard]] std::expected<ChosenCompiler, std::string> chooseCompiler(const RuntimeEnvironment& env,
                                                                        const ProjectToolchain& project,
                                                                        CSources cSources);

}  // namespace scrap::Command
