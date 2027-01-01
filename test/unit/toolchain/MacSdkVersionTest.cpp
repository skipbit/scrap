#include "toolchain/MacSdkVersion.h"

#include "support/ScopedVariable.h"
#include "support/TempDirectory.h"
#include "toolchain/MacSdk.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

using namespace scrap::Toolchain;
using scrap::TestSupport::ScopedVariable;
using scrap::TestSupport::TempDirectory;

/**
 * Availability.h gives the version by the name of another macro, or as a
 * number, and a patch is told only when there is one.
 */
TEST(MacSdkVersionTest, ReadsTheVersionTheSdkDefines)
{
    EXPECT_EQ(readSdkVersion("#define __MAC_15_2 150200\n#define __MAC_OS_X_VERSION_MAX_ALLOWED __MAC_15_2\n"), "15.2");
    EXPECT_EQ(readSdkVersion("#define __MAC_OS_X_VERSION_MAX_ALLOWED 270300\n"), "27.3");
    EXPECT_EQ(readSdkVersion("#define __MAC_OS_X_VERSION_MAX_ALLOWED 130301\n"), "13.3.1");
    EXPECT_EQ(readSdkVersion("#define __MAC_OS_X_VERSION_MAX_ALLOWED 101500\n"), "10.15");
}

TEST(MacSdkVersionTest, ReadsNoVersionFromMacrosThatNameNone)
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
TEST(MacSdkVersionTest, AsksTheCompilerForTheSdkOfItsArguments)
{
    const TempDirectory temp;
    const auto compiler = temp.writeScript("c++", R"([ "$1 $2" = "-isysroot /sdk" ] || exit 1
echo '#define __MAC_OS_X_VERSION_MAX_ALLOWED 150200'
)");

    EXPECT_EQ(askSdkVersion(compiler, { "-isysroot", "/sdk" }), "15.2");
    EXPECT_EQ(askSdkVersion(compiler, {}), std::nullopt);
    EXPECT_EQ(askSdkVersion(temp.path() / "missing", {}), std::nullopt);
}

/**
 * A project may have a file named as the header of the SDK is, which is not
 * the one to read.
 */
TEST(MacSdkVersionTest, PassesOverAHeaderOfTheSameNameInTheProject)
{
    const TempDirectory temp;
    temp.writeFile("sdk/Availability.h", "#define __MAC_OS_X_VERSION_MAX_ALLOWED 150200\n");
    temp.writeFile("project/Availability.h", "#define __MAC_OS_X_VERSION_MAX_ALLOWED 120300\n");
    const std::filesystem::path previous = std::filesystem::current_path();
    std::filesystem::current_path(temp.path() / "project");

    const auto version = askSdkVersion(SCRAP_TEST_CXX, { "-isystem", (temp.path() / "sdk").string() });

    std::filesystem::current_path(previous);
    EXPECT_EQ(version, "15.2");
}

/**
 * What is made to ask the compiler is gone once it has answered.
 */
TEST(MacSdkVersionTest, LeavesNothingBehind)
{
    const TempDirectory temp;
    temp.writeFile("sdk/Availability.h", "#define __MAC_OS_X_VERSION_MAX_ALLOWED 150200\n");
    const auto temporary = temp.makeDirectory("tmp");
    const ScopedVariable variable{ "TMPDIR", temporary.string() };

    EXPECT_EQ(askSdkVersion(SCRAP_TEST_CXX, { "-isystem", (temp.path() / "sdk").string() }), "15.2");

    EXPECT_TRUE(std::filesystem::is_empty(temporary));
}

/**
 * Without a directory to ask from, the version cannot be told.
 */
TEST(MacSdkVersionTest, TellsNothingWithoutATemporaryDirectory)
{
    const TempDirectory temp;
    const auto compiler = temp.writeScript("c++", "echo '#define __MAC_OS_X_VERSION_MAX_ALLOWED 150200'\n");
    const ScopedVariable variable{ "TMPDIR", (temp.path() / "missing").string() };

    EXPECT_EQ(askSdkVersion(compiler, {}), std::nullopt);
}

#if defined(__APPLE__)
/**
 * The compiler of the system tells the version the SDK xcrun names states of
 * itself, also when it builds for an older macOS.
 */
TEST(MacSdkVersionTest, TheCompilerTellsTheVersionOfTheSdkItIsGiven)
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
