#include "command/ToolchainDiagnostic.h"

#include "command/Diagnostic.h"
#include "toolchain/GlobalConfigFile.h"
#include "toolchain/InstalledToolchain.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <system_error>

using namespace scrap::Command;
using namespace scrap::Toolchain;

namespace {

const std::filesystem::path File = "/home/me/scrap/config.toml";
const std::string PermissionLine = "hint: check the permissions of the path\n";

}  // namespace

/**
 * The toolchain scrap.lock fixes that --offline keeps out is named with the
 * way to install it.
 */
TEST(ToolchainDiagnosticTest, RendersAFixedToolchainThatNeedsTheNetwork)
{
    EXPECT_EQ(renderFixedNeedsNetwork("gcc@15.2.0"),
              "error: cannot install the toolchain 'gcc@15.2.0' that scrap.lock fixes, and --offline forbids using the network\n"
              "hint: run the command once without --offline to install it\n");
}

/**
 * Another build in the index is reported with both digests.
 */
TEST(ToolchainDiagnosticTest, RendersAnIndexThatListsAnotherBuild)
{
    EXPECT_EQ(renderIndexNotTheLockedBuild("gcc@15.2.0", "sha256:b", "sha256:a"),
              "error: the toolchain index lists another build of 'gcc@15.2.0' than the one scrap.lock fixes\n"
              "note: scrap.lock fixes sha256:a\n"
              "note: the index lists sha256:b\n");
}

/**
 * Without a place to keep toolchains, the text names both variables and the
 * one to set.
 */
TEST(ToolchainDiagnosticTest, RendersNoScrapHome)
{
    EXPECT_EQ(renderDiagnostic(describeNoScrapHome()),
              "error: cannot tell where to keep toolchains: SCRAP_HOME and HOME are both unset\n"
              "hint: set SCRAP_HOME to the directory to keep them in, and run the command again\n");
}

/**
 * A fault in the text is pointed at as a compiler points at one, with the
 * key when there is one.
 */
TEST(ToolchainDiagnosticTest, RendersAFaultInTheConfigText)
{
    EXPECT_EQ(renderGlobalConfigFileError(File, GlobalConfigFault{ .line = 2, .column = 13, .key = "defaults.toolchain", .message = "expected a string" }),
              "/home/me/scrap/config.toml:2:13: error: defaults.toolchain: expected a string\n"
              "hint: fix the file, or remove it to clear the settings it holds\n");
    EXPECT_EQ(renderGlobalConfigFileError(File, GlobalConfigFault{ .line = 1, .column = 10, .key = "", .message = "unexpected end of line" }),
              "/home/me/scrap/config.toml:1:10: error: unexpected end of line\n"
              "hint: fix the file, or remove it to clear the settings it holds\n");
}

/**
 * A file that cannot be read names its path and points at permissions.
 */
TEST(ToolchainDiagnosticTest, RendersAConfigFileThatCannotBeRead)
{
    EXPECT_EQ(renderGlobalConfigFileError(File, CannotReadConfig{ .path = File }), "error: cannot read '/home/me/scrap/config.toml'\n" + PermissionLine);
}

/**
 * A directory or file that cannot be written names its path and the
 * operating system's reason.
 */
TEST(ToolchainDiagnosticTest, RendersAConfigFileThatCannotBeWritten)
{
    const std::error_code denied = std::make_error_code(std::errc::permission_denied);

    EXPECT_EQ(renderGlobalConfigFileError(File, CannotCreateDirectory{ .path = File.parent_path(), .code = denied }),
              "error: cannot create '/home/me/scrap': " + denied.message() + "\n" + PermissionLine);
    EXPECT_EQ(renderGlobalConfigFileError(File, CannotWriteConfig{ .path = File, .code = denied }),
              "error: cannot write '/home/me/scrap/config.toml': " + denied.message() + "\n" + PermissionLine);
}

/**
 * Each reason no installed toolchain can be used names the specifier as it
 * was written, where it needs one, and the command that fixes it.
 */
TEST(ToolchainDiagnosticTest, RendersWhyNoInstalledToolchainCanBeUsed)
{
    EXPECT_EQ(renderDiagnostic(describeInstalledToolchainFault("gcc@15", ToolchainNamedIn::Variable, NoToolchainForHost{})), renderDiagnostic(describeNoToolchainForHost(ToolchainNamedIn::Variable)));
    EXPECT_EQ(renderDiagnostic(describeInstalledToolchainFault("gcc@15", ToolchainNamedIn::CommandLine, UnusableInstalled{ .reason = "its record is broken", .inaccessible = false })),
              "error: cannot use the installed toolchain: its record is broken\n"
              "hint: run 'scrap toolchain install --force gcc@15'\n");
    EXPECT_EQ(renderDiagnostic(describeInstalledToolchainFault("gcc@15", ToolchainNamedIn::CommandLine, UnusableInstalled{ .reason = "its compiler cannot be checked", .inaccessible = true })),
              "error: cannot use the installed toolchain: its compiler cannot be checked\n" + PermissionLine);
    EXPECT_EQ(renderDiagnostic(describeInstalledToolchainFault("gcc@15", ToolchainNamedIn::CommandLine, NotInstalled{})),
              "error: toolchain 'gcc@15' is not installed\n"
              "hint: run 'scrap toolchain install gcc@15'\n");
    const std::error_code denied = std::make_error_code(std::errc::permission_denied);
    EXPECT_EQ(renderDiagnostic(describeInstalledToolchainFault("gcc@15", ToolchainNamedIn::CommandLine, CannotListToolchains{ .directory = "/home/me/.scrap/toolchains/gcc", .code = denied })),
              "error: cannot list '/home/me/.scrap/toolchains/gcc': " + denied.message() + "\n" + PermissionLine);
}

/**
 * The warning gives the reason alone, since installing again is not on offer
 * where it is shown.
 */
TEST(ToolchainDiagnosticTest, WarnsOfAnInstalledToolchainThatCannotBeUsed)
{
    EXPECT_EQ(renderUnusableInstalledWarning(UnusableInstalled{ .reason = "its record is broken", .inaccessible = false }),
              "warning: cannot use the installed toolchain: its record is broken\n");
    EXPECT_EQ(renderUnusableInstalledWarning(UnusableInstalled{ .reason = "its compiler cannot be checked", .inaccessible = true }),
              "warning: cannot use the installed toolchain: its compiler cannot be checked\n" + PermissionLine);
}

/**
 * A system with no compiler names both ways to give it one: installing a
 * compiler, or pointing the environment at the one to use.
 */
TEST(ToolchainDiagnosticTest, RendersASystemWithNoCompiler)
{
    EXPECT_EQ(renderNoCompilerFound(),
              "error: no C++ compiler found\n"
              "hint: install a C++ compiler, or set CXX to the one to use\n");
}

/**
 * A compiler the environment asked for and cannot be run names the value it
 * gave, and both ways out: pointing CXX at a program, or leaving it unset.
 */
TEST(ToolchainDiagnosticTest, RendersACompilerRequestThatCannotBeRun)
{
    EXPECT_EQ(renderUnusableCompilerRequest("ccache g++"),
              "error: CXX names 'ccache g++', which cannot be run\n"
              "hint: set CXX to the path of a compiler, or unset it to search for one\n");
}

/**
 * The value reaches the terminal as text, since the environment can hold any
 * byte and an escape sequence would otherwise be acted on.
 */
TEST(ToolchainDiagnosticTest, EscapesAControlCharacterInACompilerRequest)
{
    EXPECT_EQ(renderUnusableCompilerRequest("g++\x1b[31m"),
              "error: CXX names 'g++\\x1B[31m', which cannot be run\n"
              "hint: set CXX to the path of a compiler, or unset it to search for one\n");
}

/**
 * A build with C sources and no C compiler is told how to provide one, as a
 * build without a C++ compiler is.
 */
TEST(ToolchainDiagnosticTest, RendersNoCCompilerFound)
{
    EXPECT_EQ(renderNoCCompilerFound(),
              "error: no C compiler found\n"
              "hint: install a C compiler, or set CC to the one to use\n");
}

/**
 * A build with C sources and no C compiler, where nothing chose a toolchain,
 * is told how to select an installed one, as a build without a C++ compiler
 * is.
 */
TEST(ToolchainDiagnosticTest, RendersNoCCompilerWithAnInstalledToolchain)
{
    EXPECT_EQ(renderNoCCompilerWithInstalled("gcc@15.2.0"),
              "error: no C compiler found\n"
              "hint: select an installed toolchain with 'scrap toolchain select <toolchain>', such as 'gcc@15.2.0'\n");
}

/**
 * A record that names no C compiler is answered with both ways to build C:
 * installing again, and the compilers of the system.
 */
TEST(ToolchainDiagnosticTest, RendersARecordThatNamesNoCCompiler)
{
    EXPECT_EQ(renderNoCCompilerRecorded("gcc@15.2.0", "'/home/.scrap/toolchains/gcc/15.2.0/linux-x86_64/.scrap-toolchain.toml' names no C compiler"),
              "error: cannot use the installed toolchain: '/home/.scrap/toolchains/gcc/15.2.0/linux-x86_64/.scrap-toolchain.toml' names no C compiler\n"
              "hint: run 'scrap toolchain install --force gcc@15.2.0' if an earlier scrap installed it, or set SCRAP_TOOLCHAIN to system to use the compilers found on the system\n");
}

/**
 * A C compiler the environment asked for and cannot be run names CC and the
 * value it gave, escaped as a CXX value is.
 */
TEST(ToolchainDiagnosticTest, RendersAnUnusableCCompilerRequest)
{
    EXPECT_EQ(renderUnusableCCompilerRequest("gcc\x1b[31m"),
              "error: CC names 'gcc\\x1B[31m', which cannot be run\n"
              "hint: set CC to the path of a compiler, or unset it to search for one\n");
}

/**
 * A host without toolchains is answered with how to choose the system's
 * compiler where the toolchain was named, since a place earlier in the
 * order would otherwise still name it.
 */
TEST(ToolchainDiagnosticTest, RendersAHostWithoutToolchainsByWhereTheToolchainWasNamed)
{
    const std::string error = "error: no toolchain is built for this host\n";
    const std::string selectSystem = "hint: run 'scrap toolchain select system' to use the compiler found on the system\n";
    EXPECT_EQ(renderDiagnostic(describeNoToolchainForHost()), error);
    EXPECT_EQ(renderDiagnostic(describeNoToolchainForHost(ToolchainNamedIn::CommandLine)), error + selectSystem);
    EXPECT_EQ(renderDiagnostic(describeNoToolchainForHost(ToolchainNamedIn::GlobalDefault)), error + selectSystem);
    EXPECT_EQ(renderDiagnostic(describeNoToolchainForHost(ToolchainNamedIn::Variable)),
              error + "hint: set SCRAP_TOOLCHAIN to system, or unset it, to use the compiler found on the system\n");
    EXPECT_EQ(renderDiagnostic(describeNoToolchainForHost(ToolchainNamedIn::Project)),
              error + "hint: set name under [toolchain] in scrap.toml to \"system\" to use the compiler found on the system\n");
}

/**
 * A value that is no specifier is echoed cut, as CXX is, so a long value
 * from the environment or the command line does not fill the terminal.
 */
TEST(ToolchainDiagnosticTest, CutsALongValueThatIsNoSpecifier)
{
    const std::string kept(64, 'g');
    const std::string cut = kept + "g";

    EXPECT_EQ(renderToolchainVariableNotASpecifier(cut, "its family is too long"),
              "error: SCRAP_TOOLCHAIN holds '" + kept + "...', which is not a toolchain specifier: its family is too long\n"
                                                        "hint: set it to <family>[@<version>], such as 'gcc@15', or to system, or unset it\n");
    EXPECT_EQ(renderDiagnostic(describeNotASpecifier(cut, "its family is too long")),
              "error: '" + kept + "...' is not a toolchain specifier: its family is too long\n"
                                  "hint: write it as <family>[@<version>], such as 'gcc@15', or as system\n");
    EXPECT_EQ(renderDiagnostic(describeNotASpecifier(kept, "its family is too long")).substr(0, 72), "error: '" + kept);
    EXPECT_EQ(renderDiagnostic(describeNotASpecifier("gcc@\xef\xbc\x91", "its version is not numbers joined by dots")).substr(0, 16), "error: 'gcc@\xef\xbc\x91'");
}
