#include "cmake/CmakeBuild.h"

#include "support/ScopedVariable.h"
#include "support/TempDirectory.h"
#include "tool/ExternalTool.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using namespace scrap::Cmake;
using scrap::TestSupport::ScopedVariable;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * The directories PATH lists.
 */
std::vector<std::filesystem::path> searchPaths()
{
    const char* const path = std::getenv("PATH");  // NOLINT(concurrency-mt-unsafe): the tests run in one thread
    std::vector<std::filesystem::path> directories;
    for (const auto part : std::string_view{ (path != nullptr) ? path : "" } | std::views::split(':')) {
        directories.emplace_back(std::string_view{ part });
    }
    return directories;
}

/**
 * The program named @p name on PATH, failing the test without one.
 */
std::filesystem::path program(const std::string_view name)
{
    const auto found = scrap::Tool::findTool(name, searchPaths());
    EXPECT_TRUE(found.has_value()) << name;
    return found.value_or(std::filesystem::path{});
}

/**
 * Write a CMake project at @p directory below @p temp that installs the
 * library x and its header, after running @p commands.
 */
void writeProject(const TempDirectory& temp, const std::string& directory, const std::string& commands = {})
{
    temp.writeFile(directory + "/CMakeLists.txt",
                   "cmake_minimum_required(VERSION 3.15...3.31)\nproject(x CXX)\n" + commands
                       + "add_library(x x.cpp)\ninstall(TARGETS x ARCHIVE DESTINATION \"${CMAKE_INSTALL_PREFIX}/lib\")\ninstall(FILES x.h DESTINATION include)\n");
    temp.writeFile(directory + "/x.cpp", "int x() { return 1; }\n");
    temp.writeFile(directory + "/x.h", "int x();\n");
}

/**
 * The request to build the project at @p source below @p temp, as a copy
 * when @p copied.
 */
BuildRequest requestFor(const TempDirectory& temp, const std::string& source, const bool copied)
{
    const std::filesystem::path root = temp.path() / source;
    return BuildRequest{ .cmake = { .name = "cmake", .program = program("cmake"), .version = "1" },
                         .generator = findGenerator(searchPaths()).value_or(""),
                         .tools = { .cCompiler = program("cc"), .cxxCompiler = program("c++"), .archiver = program("ar"), .cArguments = {}, .cxxArguments = {}, .linkArguments = {}, .runtimeLibraryDirectories = {} },
                         .source = { .root = root, .copied = copied ? std::optional{ root } : std::nullopt },
                         .directory = temp.path() / "deps/x",
                         .buildType = "Debug",
                         .arguments = {},
                         .parallelism = 2 };
}

/**
 * What CMake wrote when building @p request failed in @p phase, failing the
 * test when it did not.
 */
std::string outputOfFailure(const BuildRequest& request, const BuildPhase phase)
{
    const auto built = buildAndInstall(request);
    if (built.has_value()) {
        ADD_FAILURE() << "the build succeeded";
        return {};
    }
    const auto* failed = std::get_if<CmakeFailed>(&built.error());
    if (failed == nullptr) {
        ADD_FAILURE() << "CMake was not run";
        return {};
    }
    EXPECT_EQ(failed->phase, phase);
    const auto* exited = std::get_if<scrap::Tool::ToolFailed>(&failed->failure);
    return (exited != nullptr) ? exited->output : std::string{};
}

}  // namespace

/**
 * A project that renames its own files is built from a copy, so the files it
 * came as stay as they were.
 */
TEST(CmakeBuildTest, BuildsACopyOfFilesThatMustNotChange)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", "file(RENAME ${CMAKE_CURRENT_SOURCE_DIR}/old ${CMAKE_CURRENT_SOURCE_DIR}/new)\n");
    temp.writeFile("store/x/old", "");
    const BuildRequest request = requestFor(temp, "store/x", true);
    EXPECT_FALSE(isInstalled(request));

    ASSERT_TRUE(buildAndInstall(request).has_value());

    const std::filesystem::path installed = installDirectory(request.directory);
    EXPECT_TRUE(std::filesystem::exists(installed / "lib/libx.a"));
    EXPECT_EQ(temp.readFile(installed / "include/x.h"), "int x();\n");
    EXPECT_TRUE(std::filesystem::exists(temp.path() / "store/x/old"));
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "store/x/new"));
    EXPECT_TRUE(isInstalled(request));
}

/**
 * A copy is built once for a request, and from nothing for another one.
 */
TEST(CmakeBuildTest, BuildsACopyOnceForARequest)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", "if(LATER)\nfile(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/x.h \"int later();\")\nendif()\n");
    BuildRequest request = requestFor(temp, "store/x", true);
    ASSERT_TRUE(buildAndInstall(request).has_value());
    const std::filesystem::path left = temp.writeFile("deps/x/cmake/left", "");

    ASSERT_TRUE(buildAndInstall(request).has_value());
    EXPECT_TRUE(std::filesystem::exists(left));

    request.arguments = { "-DLATER=ON" };
    EXPECT_FALSE(isInstalled(request));
    ASSERT_TRUE(buildAndInstall(request).has_value());
    EXPECT_FALSE(std::filesystem::exists(left));
    EXPECT_EQ(temp.readFile(installDirectory(request.directory) / "include/x.h"), "int later();");
}

/**
 * A copy is built again once what was installed is removed.
 */
TEST(CmakeBuildTest, InstallsAgainWhatWasRemoved)
{
    const TempDirectory temp;
    writeProject(temp, "store/x");
    const BuildRequest request = requestFor(temp, "store/x", true);
    ASSERT_TRUE(buildAndInstall(request).has_value());
    std::filesystem::remove_all(installDirectory(request.directory));

    EXPECT_FALSE(isInstalled(request));
    ASSERT_TRUE(buildAndInstall(request).has_value());

    EXPECT_TRUE(std::filesystem::exists(installDirectory(request.directory) / "lib/libx.a"));
}

/**
 * The whole tree a project lies in is copied, as it may read files above its
 * own directory.
 */
TEST(CmakeBuildTest, CopiesTheTreeAProjectLiesIn)
{
    const TempDirectory temp;
    writeProject(temp, "store/part/x", "file(READ ${CMAKE_CURRENT_SOURCE_DIR}/../../above text)\n");
    temp.writeFile("store/above", "");
    BuildRequest request = requestFor(temp, "store/part/x", true);
    request.source.copied = temp.path() / "store";

    ASSERT_TRUE(buildAndInstall(request).has_value());

    EXPECT_TRUE(std::filesystem::exists(installDirectory(request.directory) / "lib/libx.a"));
}

/**
 * Files that can change are built where they are, and an edit is installed
 * however soon it follows the build.
 */
TEST(CmakeBuildTest, InstallsAnEditOfFilesThatCanChange)
{
    const TempDirectory temp;
    writeProject(temp, "x");
    const BuildRequest request = requestFor(temp, "x", false);
    ASSERT_TRUE(buildAndInstall(request).has_value());
    const std::filesystem::path left = temp.writeFile("deps/x/cmake/left", "");
    const auto time = std::filesystem::last_write_time(temp.path() / "x/x.h");
    std::filesystem::last_write_time(temp.writeFile("x/x.h", "int edited();\n"), time);

    EXPECT_FALSE(isInstalled(request));
    ASSERT_TRUE(buildAndInstall(request).has_value());

    EXPECT_EQ(temp.readFile(installDirectory(request.directory) / "include/x.h"), "int edited();\n");
    EXPECT_TRUE(std::filesystem::exists(left));
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "deps/x/source"));
}

/**
 * What did not change keeps its time when it is installed again, so what
 * uses it is not compiled again.
 */
TEST(CmakeBuildTest, KeepsTheTimeOfWhatDidNotChange)
{
    const TempDirectory temp;
    writeProject(temp, "x");
    const BuildRequest request = requestFor(temp, "x", false);
    ASSERT_TRUE(buildAndInstall(request).has_value());
    const std::filesystem::path header = installDirectory(request.directory) / "include/x.h";
    const std::filesystem::path library = installDirectory(request.directory) / "lib/libx.a";
    const auto headerTime = std::filesystem::last_write_time(header);
    const auto libraryTime = std::filesystem::last_write_time(library);

    ASSERT_TRUE(buildAndInstall(request).has_value());

    EXPECT_EQ(std::filesystem::last_write_time(header), headerTime);
    EXPECT_EQ(std::filesystem::last_write_time(library), libraryTime);
}

/**
 * The compiler flags and the DESTDIR of the environment do not reach CMake.
 */
TEST(CmakeBuildTest, WithholdsTheFlagsOfTheEnvironment)
{
    const TempDirectory temp;
    writeProject(temp, "store/x");
    const ScopedVariable cFlags{ "CFLAGS", "--no-such-flag" };
    const ScopedVariable cxxFlags{ "CXXFLAGS", "--no-such-flag" };
    const ScopedVariable linkFlags{ "LDFLAGS", "--no-such-flag" };
    const ScopedVariable elsewhere{ "DESTDIR", (temp.path() / "elsewhere").string() };
    const BuildRequest request = requestFor(temp, "store/x", true);

    ASSERT_TRUE(buildAndInstall(request).has_value());

    EXPECT_TRUE(std::filesystem::exists(installDirectory(request.directory) / "lib/libx.a"));
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "elsewhere"));
}

/**
 * A copy below the git repository of the user does not read the version of
 * that repository as its own.
 */
TEST(CmakeBuildTest, KeepsACopyFromTheRepositoryItLiesIn)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", "execute_process(COMMAND git rev-parse --show-toplevel WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} RESULT_VARIABLE found OUTPUT_QUIET ERROR_QUIET)\n"
                                  "if(found EQUAL 0)\nmessage(FATAL_ERROR \"reads another repository\")\nendif()\n");
    ASSERT_EQ(std::system(("git init -q '" + temp.path().string() + "'").c_str()), 0);  // NOLINT(concurrency-mt-unsafe): the tests run in one thread

    const auto built = buildAndInstall(requestFor(temp, "store/x", true));

    EXPECT_TRUE(built.has_value());
}

/**
 * A failure tells what CMake was doing and what it wrote, and a build that
 * failed is not taken for an installed one.
 */
TEST(CmakeBuildTest, TellsWhatFailed)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", "if(STOP)\nmessage(FATAL_ERROR \"stopped here\")\nendif()\n");
    BuildRequest request = requestFor(temp, "store/x", true);
    request.arguments = { "-DSTOP=ON" };
    EXPECT_NE(outputOfFailure(request, BuildPhase::Configure).find("stopped here"), std::string::npos);

    request.arguments = {};
    temp.writeFile("store/x/x.cpp", "#error not compiled\n");
    EXPECT_NE(outputOfFailure(request, BuildPhase::Build).find("not compiled"), std::string::npos);
    EXPECT_FALSE(isInstalled(request));
}

/**
 * Ninja is chosen over Make, and nothing without either.
 */
TEST(CmakeBuildTest, ChoosesTheGeneratorByTheProgramsThereAre)
{
    const TempDirectory temp;
    EXPECT_EQ(findGenerator({ temp.path() }), std::nullopt);
    temp.writeScript("make", "");
    EXPECT_EQ(findGenerator({ temp.path() }), "Unix Makefiles");
    temp.writeScript("ninja", "");
    EXPECT_EQ(findGenerator({ temp.path() }), "Ninja");
}
