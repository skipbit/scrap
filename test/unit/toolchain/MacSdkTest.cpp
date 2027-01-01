#include "toolchain/MacSdk.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using namespace scrap::Toolchain;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * A query that tells @p answer and counts how often it was asked.
 */
SdkPathQuery answering(std::optional<std::filesystem::path> answer, int& asked)
{
    return [answer = std::move(answer), &asked]() {
        ++asked;
        return answer;
    };
}

}  // anonymous namespace

TEST(MacSdkTest, PointsTheCompilerAtTheSdkOnDarwin)
{
    int asked = 0;

    const auto arguments = sdkArguments(false, "darwin", "", answering("/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk", asked));

    ASSERT_TRUE(arguments.has_value());
    EXPECT_EQ(*arguments, (std::vector<std::string>{ "-isysroot", "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk" }));
    EXPECT_EQ(asked, 1);
}

/**
 * The compiler reads SDKROOT itself, so the SDK it names is left to it.
 */
TEST(MacSdkTest, LeavesTheSdkTheEnvironmentNamesToTheCompiler)
{
    int asked = 0;

    const auto arguments = sdkArguments(false, "darwin", "/sdk", answering("/other", asked));

    ASSERT_TRUE(arguments.has_value());
    EXPECT_TRUE(arguments->empty());
    EXPECT_EQ(asked, 0);
}

/**
 * The compiler of the system finds the SDK itself, so it is given nothing.
 */
TEST(MacSdkTest, GivesNothingToACompilerThatFindsTheSdkItself)
{
    int asked = 0;

    const auto arguments = sdkArguments(true, "darwin", "", answering("/sdk", asked));

    ASSERT_TRUE(arguments.has_value());
    EXPECT_TRUE(arguments->empty());
    EXPECT_EQ(asked, 0);
}

TEST(MacSdkTest, NeedsNoSdkElsewhere)
{
    int asked = 0;

    const auto arguments = sdkArguments(false, "linux", "", answering("/sdk", asked));

    ASSERT_TRUE(arguments.has_value());
    EXPECT_TRUE(arguments->empty());
    EXPECT_EQ(asked, 0);
}

TEST(MacSdkTest, ReportsAnSdkThatCannotBeFound)
{
    int asked = 0;

    EXPECT_FALSE(sdkArguments(false, "darwin", "", answering(std::nullopt, asked)).has_value());
}

TEST(MacSdkTest, TellsAToolTheSdkOnDarwin)
{
    int asked = 0;

    EXPECT_EQ(sdkVariables(true, "darwin", "", answering("/sdk", asked)), std::vector<std::string>{ "SDKROOT=/sdk" });
    EXPECT_EQ(asked, 1);
}

/**
 * A tool inherits the SDK the environment names, and needs none elsewhere or
 * when the commands name it.
 */
TEST(MacSdkTest, AsksForNoSdkAToolHasOrDoesNotNeed)
{
    int asked = 0;

    EXPECT_TRUE(sdkVariables(true, "darwin", "/named", answering("/sdk", asked)).empty());
    EXPECT_TRUE(sdkVariables(true, "linux", "", answering("/sdk", asked)).empty());
    EXPECT_TRUE(sdkVariables(false, "darwin", "", answering("/sdk", asked)).empty());
    EXPECT_EQ(asked, 0);
}

TEST(MacSdkTest, TellsAToolNothingWhenNoSdkIsFound)
{
    int asked = 0;

    EXPECT_TRUE(sdkVariables(true, "darwin", "", answering(std::nullopt, asked)).empty());
    EXPECT_EQ(asked, 1);
}

/**
 * Availability.h gives the version by the name of another macro, or as a
 * number, and a patch is told only when there is one.
 */
TEST(MacSdkTest, ReadsTheVersionTheSdkDefines)
{
    EXPECT_EQ(readSdkVersion("#define __MAC_15_2 150200\n#define __MAC_OS_X_VERSION_MAX_ALLOWED __MAC_15_2\n"), "15.2");
    EXPECT_EQ(readSdkVersion("#define __MAC_OS_X_VERSION_MAX_ALLOWED 270300\n"), "27.3");
    EXPECT_EQ(readSdkVersion("#define __MAC_OS_X_VERSION_MAX_ALLOWED 130301\n"), "13.3.1");
    EXPECT_EQ(readSdkVersion("#define __MAC_OS_X_VERSION_MAX_ALLOWED 101500\n"), "10.15");
}

TEST(MacSdkTest, ReadsNoVersionFromMacrosThatNameNone)
{
    EXPECT_EQ(readSdkVersion(""), std::nullopt);
    EXPECT_EQ(readSdkVersion("#define __MAC_15_2 150200\n"), std::nullopt);
    EXPECT_EQ(readSdkVersion("#define __MAC_OS_X_VERSION_MAX_ALLOWED __MAC_15_2\n"), std::nullopt);
    EXPECT_EQ(readSdkVersion("#define __MAC_OS_X_VERSION_MAX_ALLOWED 1090\n"), std::nullopt);
}

/**
 * The compiler is asked with the arguments of the build, as they may name the
 * SDK.
 */
TEST(MacSdkTest, AsksTheCompilerForTheSdkOfItsArguments)
{
    const TempDirectory temp;
    const auto compiler = temp.writeScript("c++", R"([ "$1 $2 $3 $4" = "-isysroot /sdk -include Availability.h" ] || exit 1
echo '#define __MAC_OS_X_VERSION_MAX_ALLOWED 150200'
)");

    EXPECT_EQ(askSdkVersion(compiler, { "-isysroot", "/sdk" }), "15.2");
    EXPECT_EQ(askSdkVersion(compiler, {}), std::nullopt);
    EXPECT_EQ(askSdkVersion(temp.path() / "missing", {}), std::nullopt);
}

#if defined(__APPLE__)
/**
 * xcrun names a directory on a Mac with the Command Line Tools, as every
 * Mac that builds scrap has.
 */
TEST(MacSdkTest, AsksXcrunForTheSdk)
{
    const std::optional<std::filesystem::path> sdk = askXcrunForSdkPath();

    ASSERT_TRUE(sdk.has_value());
    EXPECT_TRUE(std::filesystem::is_directory(*sdk)) << sdk->string();
}

/**
 * The compiler of the system tells the version the SDK xcrun names states of
 * itself, also when it builds for an older macOS.
 */
TEST(MacSdkTest, TheCompilerTellsTheVersionOfTheSdkItIsGiven)
{
    const auto sdk = askXcrunForSdkPath();
    ASSERT_TRUE(sdk.has_value());
    std::ifstream settings{ *sdk / "SDKSettings.json" };
    std::string stated{ std::istreambuf_iterator<char>{ settings }, {} };
    std::erase_if(stated, [](const char c) {
        return (c == ' ') || (c == '\n');
    });

    const auto version = askSdkVersion("/usr/bin/c++", { "-isysroot", sdk->string() });

    ASSERT_TRUE(version.has_value());
    EXPECT_NE(stated.find("\"Version\":\"" + *version + "\""), std::string::npos) << *version << '\n'
                                                                                  << stated;
    EXPECT_EQ(askSdkVersion("/usr/bin/c++", { "-isysroot", sdk->string(), "-mmacosx-version-min=11.0" }), version);
}
#endif
