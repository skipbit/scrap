#include "command/CmakeText.h"

#include "cmake/CmakeBuild.h"
#include "cmake/InstalledLibraries.h"
#include "tool/ExternalTool.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

using namespace scrap::Command;
using scrap::Cmake::BuildPhase;
using scrap::Cmake::CmakeFailed;
using scrap::Cmake::LibraryNotInstalled;
using scrap::Cmake::NotPrepared;
using scrap::Tool::ExternalTool;
using scrap::Tool::ToolFailed;

namespace {

/// The CMake the failures are of.
const ExternalTool Cmake{ .name = "cmake", .program = "/usr/bin/cmake", .version = "3.28.3" };

}  // namespace

/**
 * A program that is missing is named with the dependency that needs it and
 * how to install it.
 */
TEST(CmakeTextTest, SaysWhatIsMissingAndHowToInstallIt)
{
    EXPECT_EQ(renderNoCmake("fmt"),
              "error: cannot build the dependency 'fmt': there is no cmake command on PATH\n"
              "hint: install CMake from https://cmake.org/download/ or with the package manager of the system, and run the command again\n");
    EXPECT_EQ(renderNoBuildProgram("fmt"),
              "error: cannot build the dependency 'fmt': there is no ninja or make command on PATH for CMake to build with\n"
              "hint: install Ninja or Make, and run the command again\n");
}

TEST(CmakeTextTest, AlignsTheProgressWithThatOfTheBuild)
{
    EXPECT_EQ(renderCmakeBuilding("fmt"), "    Building fmt with CMake\n");
}

/**
 * A run of CMake that failed tells which step it was and what it wrote.
 */
TEST(CmakeTextTest, RendersTheStepThatFailedWithWhatCmakeWrote)
{
    const ToolFailed failed{ .exitCode = 1, .signal = std::nullopt, .output = "CMake Error: no\n" };
    const std::string rest = " the dependency 'fmt' with CMake\nCMake Error: no\n"
                             "hint: see what CMake reported above; cmake-args in [dependencies.fmt] gives it options of the dependency\n";

    EXPECT_EQ(renderCmakeFailure("fmt", Cmake, CmakeFailed{ .phase = BuildPhase::Configure, .failure = failed }, false), "error: failed to configure" + rest);
    EXPECT_EQ(renderCmakeFailure("fmt", Cmake, CmakeFailed{ .phase = BuildPhase::Build, .failure = failed }, false), "error: failed to build" + rest);
    EXPECT_EQ(renderCmakeFailure("fmt", Cmake, CmakeFailed{ .phase = BuildPhase::Install, .failure = failed }, false), "error: failed to install" + rest);
    EXPECT_EQ(renderCmakeFailure("fmt", Cmake, CmakeFailed{ .phase = BuildPhase::Build, .failure = failed }, true),
              "error: failed to build" + rest + "hint: --offline keeps what the dependency fetches with FetchContent from the network; build once without it to fetch that\n");
}

/**
 * A build that stopped at warnings made errors tells the arguments that have
 * them stay warnings; CMake itself compiles nothing it would stop at.
 */
TEST(CmakeTextTest, TellsHowWarningsStayWarnings)
{
    const ToolFailed failed{ .exitCode = 1, .signal = std::nullopt, .output = "a.cpp:1:1: error: a \x1b[01;31m[-Werror=shadow]\x1b[m\na.cpp:2:1: error: b [-Werror=conversion]\n" };

    const std::string built = renderCmakeFailure("fmt", Cmake, CmakeFailed{ .phase = BuildPhase::Build, .failure = failed }, false);
    const std::string configured = renderCmakeFailure("fmt", Cmake, CmakeFailed{ .phase = BuildPhase::Configure, .failure = failed }, false);

    EXPECT_TRUE(built.ends_with("hint: the dependency makes errors of warnings; have them stay warnings with cmake-args = [\"-DCMAKE_CXX_FLAGS=-Wno-error=shadow -Wno-error=conversion\"] in [dependencies.fmt], or CMAKE_C_FLAGS for C sources, or with an option of the dependency\n")) << built;
    EXPECT_TRUE(configured.ends_with("hint: see what CMake reported above; cmake-args in [dependencies.fmt] gives it options of the dependency\n")) << configured;
}

TEST(CmakeTextTest, RendersAFileThatCouldNotBeWritten)
{
    EXPECT_EQ(renderCmakeFailure("fmt", Cmake, NotPrepared{ .path = "/p/build", .reason = "No space left on device" }, false),
              "error: cannot build the dependency 'fmt': cannot write '/p/build': No space left on device\n"
              "hint: check that the project directory can be written and has room\n");
}

/**
 * A library that is not installed is told with those that are, or that there
 * are none.
 */
TEST(CmakeTextTest, ListsTheLibrariesThatAreInstalled)
{
    EXPECT_EQ(renderLibraryNotInstalled("fmt", LibraryNotInstalled{ .name = "fmtt", .installed = { "fmt", "fmt-c" } }),
              "error: the dependency 'fmt' installed no static library 'fmtt'\n"
              "note: it installed 'fmt', 'fmt-c'\n"
              "hint: list in libs of [dependencies.fmt] the names of static libraries it installs\n");
    EXPECT_EQ(renderLibraryNotInstalled("fmt", LibraryNotInstalled{ .name = "fmt", .installed = {} }),
              "error: the dependency 'fmt' installed no static library 'fmt'\n"
              "note: it installed none\n"
              "hint: list in libs of [dependencies.fmt] the names of static libraries it installs\n");
}
