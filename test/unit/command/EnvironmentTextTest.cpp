#include "command/EnvironmentText.h"

#include "command/EnvironmentItems.h"
#include "environment/EnvironmentRecord.h"

#include <gtest/gtest.h>

#include <string>
#include <system_error>

using namespace scrap::Command;
using scrap::Environment::EnvironmentChange;

/**
 * A newer glibc is told with what a program built now may need where it
 * runs.
 */
TEST(EnvironmentTextTest, TellsWhatANewerGlibcMeansWhereTheProgramRuns)
{
    EXPECT_EQ(renderBuildEnvironmentChange({ .name = std::string{ GlibcItem }, .before = "2.35", .after = "2.39" }),
              "warning: the C library is glibc 2.39, but was glibc 2.35 when this project was last built\n"
              "hint: a program built now may need glibc 2.39 or newer where it runs\n");
}

/**
 * The SDK and the compilers of the system are told with what the build
 * compiles again.
 */
TEST(EnvironmentTextTest, TellsWhatTheBuildCompilesAgain)
{
    EXPECT_EQ(renderBuildEnvironmentChange({ .name = std::string{ MacSdkItem }, .before = "14.5", .after = "15.2" }),
              "warning: the macOS SDK is 15.2, but was 14.5 when this project was last built\n"
              "hint: the sources that read its headers are compiled again\n");
    EXPECT_EQ(renderBuildEnvironmentChange({ .name = std::string{ SystemCxxCompilerItem }, .before = "gcc 13.3.0", .after = "gcc 14.2.0" }),
              "warning: the compiler of the system is gcc 14.2.0, but was gcc 13.3.0 when the compilers of the system last built this project\n"
              "hint: the sources are compiled again with it\n");
    EXPECT_EQ(renderBuildEnvironmentChange({ .name = std::string{ SystemCCompilerItem }, .before = "gcc 13.3.0", .after = "gcc 14.2.0" }),
              "warning: the C compiler of the system is gcc 14.2.0, but was gcc 13.3.0 when the compilers of the system last built this project\n"
              "hint: the C sources are compiled again with it\n");
    EXPECT_EQ(renderBuildEnvironmentChange({ .name = std::string{ CmakeItem }, .before = "3.28.3", .after = "4.1.0" }),
              "warning: CMake is 4.1.0, but was 3.28.3 when it last built a dependency of this project\n"
              "hint: the dependencies it builds are built again with it\n");
}

/**
 * A recorded value is printed safely, as it may have been edited.
 */
TEST(EnvironmentTextTest, PrintsARecordedValueSafely)
{
    const std::string text = renderBuildEnvironmentChange({ .name = std::string{ MacSdkItem }, .before = "14\x1b[2J", .after = "15.2" });

    EXPECT_EQ(text.find('\x1b'), std::string::npos) << text;
}

/**
 * A tool is told with what may differ and how to keep using another.
 */
TEST(EnvironmentTextTest, TellsWhatANewToolMayChangeAndHowToKeepAnother)
{
    EXPECT_EQ(renderFormatToolChange({ .name = "clang-format", .before = "18.1.3", .after = "22.1.8" }),
              "warning: clang-format is 22.1.8, but was 18.1.3 when 'scrap format' last ran here\n"
              "hint: files may be formatted differently; review what it changes\n"
              "hint: scrap runs the first clang-format on PATH; to keep using another, put it first on PATH\n");
    EXPECT_EQ(renderCheckToolChange({ .name = "clang-tidy", .before = "18.1.3", .after = "22.1.8" }),
              "warning: clang-tidy is 22.1.8, but was 18.1.3 when 'scrap check' last ran here\n"
              "hint: what it reports may differ\n"
              "hint: scrap runs the first clang-tidy on PATH; to keep using another, put it first on PATH\n");
}

/**
 * A record that cannot be written is named with the reason, that a change
 * is told again, and what to look at.
 */
TEST(EnvironmentTextTest, TellsARecordThatCannotBeWritten)
{
    const std::string again = "hint: until it is recorded, a change is told again on every run\n";
    const std::error_code denied = std::make_error_code(std::errc::permission_denied);
    EXPECT_EQ(renderUnwrittenEnvironmentRecord("build/environment/debug.toml", denied),
              "warning: cannot record the environment in 'build/environment/debug.toml': " + denied.message() + '\n' + again + "hint: check the permissions of the path\n");
    const std::error_code failed = std::make_error_code(std::errc::io_error);
    EXPECT_EQ(renderUnwrittenEnvironmentRecord("build/environment/format.toml", failed),
              "warning: cannot record the environment in 'build/environment/format.toml': " + failed.message() + '\n' + again + "hint: check that the project directory can be written\n");
}
