#include "command/RuntimeEnvironmentFactory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

using namespace scrap::Command;

namespace {

/**
 * The process inputs a test gives, any of which it may leave out.
 */
struct GivenInputs {
    std::filesystem::path workingDirectory{};
    std::filesystem::path executable{};
    std::string scrapHome{};
    std::string home{};
    std::string path{};
    std::string compiler{};
    std::string cCompiler{};
    std::string toolchain{};
    std::string toolchainIndex{};
    std::string certificateFile{};
    std::string sdkRoot{};
};

/**
 * The environment made from @p given, with what it leaves out empty.
 */
RuntimeEnvironment environmentOf(const GivenInputs& given)
{
    return makeRuntimeEnvironment(ProcessInputs{
        .workingDirectory = given.workingDirectory,
        .executable = given.executable,
        .scrapHome = given.scrapHome,
        .home = given.home,
        .path = given.path,
        .compiler = given.compiler,
        .cCompiler = given.cCompiler,
        .toolchain = given.toolchain,
        .toolchainIndex = given.toolchainIndex,
        .certificateFile = given.certificateFile,
        .sdkRoot = given.sdkRoot,
    });
}

}  // namespace

TEST(RuntimeEnvironmentFactoryTest, TakesTheDirectoryOfTheExecutable)
{
    EXPECT_EQ(environmentOf({ .executable = "/opt/scrap/scrap" }).executableDirectory, std::filesystem::path{ "/opt/scrap" });
    EXPECT_FALSE(environmentOf({}).executableDirectory.has_value());
}

/**
 * PATH segments are split on ':' and preserved in order.
 */
TEST(RuntimeEnvironmentFactoryTest, SplitsPathInOrder)
{
    auto env = environmentOf({ .workingDirectory = "/project", .path = "/usr/local/bin:/usr/bin:/bin" });

    ASSERT_EQ(env.systemSearchPaths.size(), 3);
    EXPECT_EQ(env.systemSearchPaths[0], "/usr/local/bin");
    EXPECT_EQ(env.systemSearchPaths[1], "/usr/bin");
    EXPECT_EQ(env.systemSearchPaths[2], "/bin");
}

/**
 * Empty PATH segments (doubled, leading, or trailing colons) are skipped.
 */
TEST(RuntimeEnvironmentFactoryTest, SkipsEmptyPathSegments)
{
    auto env = environmentOf({ .workingDirectory = "/project", .path = ":/usr/bin::/bin:" });

    ASSERT_EQ(env.systemSearchPaths.size(), 2);
    EXPECT_EQ(env.systemSearchPaths[0], "/usr/bin");
    EXPECT_EQ(env.systemSearchPaths[1], "/bin");
}

/**
 * A non-empty SCRAP_HOME is carried as it was given.
 */
TEST(RuntimeEnvironmentFactoryTest, CarriesScrapHomeWhenNonEmpty)
{
    auto env = environmentOf({ .workingDirectory = "/project", .scrapHome = "/opt/scrap", .path = "/usr/bin" });

    EXPECT_EQ(env.scrapHome, std::filesystem::path("/opt/scrap"));
}

/**
 * Without SCRAP_HOME and HOME there is nowhere to keep what scrap installs,
 * rather than a directory named by the empty path.
 */
TEST(RuntimeEnvironmentFactoryTest, LeavesScrapHomeUnsetWithoutScrapHomeOrHome)
{
    auto env = environmentOf({ .workingDirectory = "/project", .path = "/usr/bin" });

    EXPECT_FALSE(env.scrapHome.has_value());
}

/**
 * Without SCRAP_HOME, or with it empty, scrap keeps what it installs in
 * ".scrap" below HOME.
 */
TEST(RuntimeEnvironmentFactoryTest, FallsBackToDotScrapBelowHome)
{
    auto env = environmentOf({ .workingDirectory = "/project", .home = "/home/user", .path = "/usr/bin" });

    EXPECT_EQ(env.scrapHome, std::filesystem::path("/home/user/.scrap"));
}

/**
 * SCRAP_HOME, when given, is used in place of ".scrap" below HOME.
 */
TEST(RuntimeEnvironmentFactoryTest, PrefersScrapHomeOverHome)
{
    auto env = environmentOf({ .workingDirectory = "/project", .scrapHome = "/opt/scrap", .home = "/home/user", .path = "/usr/bin" });

    EXPECT_EQ(env.scrapHome, std::filesystem::path("/opt/scrap"));
}

/**
 * A relative SCRAP_HOME or HOME is taken against the working directory, so
 * scrapHome can be written into a program and still name the same place
 * from anywhere.
 */
TEST(RuntimeEnvironmentFactoryTest, TakesARelativeHomeAgainstTheWorkingDirectory)
{
    EXPECT_EQ(environmentOf({ .workingDirectory = "/project", .scrapHome = "tools/scrap" }).scrapHome, std::filesystem::path("/project/tools/scrap"));
    EXPECT_EQ(environmentOf({ .workingDirectory = "/project", .home = "user" }).scrapHome, std::filesystem::path("/project/user/.scrap"));
}

/**
 * Empty SCRAP_HOME, HOME and PATH leave no home and no PATH directory.
 */
TEST(RuntimeEnvironmentFactoryTest, EmptyInputsLeaveNoHomeAndNoPath)
{
    auto env = environmentOf({ .workingDirectory = "/project" });

    EXPECT_FALSE(env.scrapHome.has_value());
    EXPECT_TRUE(env.systemSearchPaths.empty());
}

/**
 * workingDirectory is set directly from the cwd argument.
 */
TEST(RuntimeEnvironmentFactoryTest, WorkingDirectoryMatchesCwd)
{
    const std::filesystem::path cwd = "/some/project/root";
    auto env = environmentOf({ .workingDirectory = cwd });

    EXPECT_EQ(env.workingDirectory, cwd);
}

/**
 * The system's own search paths hold PATH alone: the directory scrap installs
 * into belongs to scrap, so what it holds is never read as the system's.
 */
TEST(RuntimeEnvironmentFactoryTest, SystemSearchPathsHoldPathAlone)
{
    auto env = environmentOf({ .workingDirectory = "/project", .scrapHome = "/opt/scrap", .path = "/usr/bin:/bin" });

    ASSERT_EQ(env.systemSearchPaths.size(), 2);
    EXPECT_EQ(env.systemSearchPaths[0], "/usr/bin");
    EXPECT_EQ(env.systemSearchPaths[1], "/bin");
    EXPECT_EQ(env.scrapHome, std::filesystem::path("/opt/scrap"));
}

/**
 * The compiler the environment asks for is carried as it was given.
 */
TEST(RuntimeEnvironmentFactoryTest, PreferredCompilerCarriesTheCompilerVariable)
{
    EXPECT_EQ(environmentOf({ .workingDirectory = "/project", .path = "/usr/bin", .compiler = "clang++" }).preferredCompiler, "clang++");
    EXPECT_EQ(environmentOf({ .workingDirectory = "/project", .path = "/usr/bin", .compiler = "/opt/gcc/bin/g++" }).preferredCompiler, "/opt/gcc/bin/g++");
}

/**
 * The C compiler the environment asks for is carried apart from the C++ one,
 * and is empty when CC is unset.
 */
TEST(RuntimeEnvironmentFactoryTest, PreferredCCompilerCarriesTheCVariable)
{
    const auto env = environmentOf({ .workingDirectory = "/project", .path = "/usr/bin", .compiler = "clang++", .cCompiler = "/opt/gcc/bin/gcc" });

    EXPECT_EQ(env.preferredCCompiler, "/opt/gcc/bin/gcc");
    EXPECT_EQ(env.preferredCompiler, "clang++");
    EXPECT_TRUE(environmentOf({ .workingDirectory = "/project", .path = "/usr/bin", .compiler = "clang++" }).preferredCCompiler.empty());
}

/**
 * The toolchain the environment chooses is carried as it was given, and is
 * empty when SCRAP_TOOLCHAIN is unset.
 */
TEST(RuntimeEnvironmentFactoryTest, RequestedToolchainCarriesTheToolchainVariable)
{
    EXPECT_EQ(environmentOf({ .workingDirectory = "/project", .toolchain = "gcc@15" }).requestedToolchain, "gcc@15");
    EXPECT_TRUE(environmentOf({ .workingDirectory = "/project" }).requestedToolchain.empty());
}

/**
 * An unset compiler variable leaves the field empty rather than standing for a
 * compiler named by the empty string.
 */
TEST(RuntimeEnvironmentFactoryTest, PreferredCompilerIsEmptyWhenUnset)
{
    EXPECT_TRUE(environmentOf({ .workingDirectory = "/project", .path = "/usr/bin" }).preferredCompiler.empty());
}

TEST(RuntimeEnvironmentFactoryTest, CarriesWhereTheIndexAndCertificatesAre)
{
    const RuntimeEnvironment env = environmentOf({ .workingDirectory = "/project", .toolchainIndex = "https://example.com/index.toml", .certificateFile = "/etc/roots.pem" });

    EXPECT_EQ(env.toolchainIndexUrl, "https://example.com/index.toml");
    EXPECT_EQ(env.certificateFile, "/etc/roots.pem");
}

TEST(RuntimeEnvironmentFactoryTest, CarriesTheSdkTheEnvironmentNames)
{
    EXPECT_EQ(environmentOf({ .workingDirectory = "/project", .sdkRoot = "/sdk" }).sdkRoot, "/sdk");
    EXPECT_TRUE(environmentOf({ .workingDirectory = "/project" }).sdkRoot.empty());
}
