#include "cmake/CmakeBuild.h"

#include "cmake/ConfigureCommand.h"
#include "support/GitTestRepository.h"
#include "support/ScopedVariable.h"
#include "support/TempDirectory.h"
#include "tool/ExternalTool.h"
#include "unit/cmake/CmakeProject.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <future>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

using namespace scrap::Cmake;
using namespace scrap::CmakeTest;
using scrap::TestSupport::GitTestRepository;
using scrap::TestSupport::ScopedVariable;
using scrap::TestSupport::TempDirectory;

namespace {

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
 * A request that ignores warning errors is built without the property that
 * makes errors of warnings, and what the compiler wrote is returned; one that
 * does not is built as its project says.
 */
TEST(CmakeBuildTest, MakesNoErrorsOfWarningsWhenToldToIgnoreThem)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", "set(CMAKE_COMPILE_WARNING_AS_ERROR ON)\nadd_compile_options(-Wall)\n");
    temp.writeFile("store/x/x.cpp", "int x() { int unused; return 1; }\n");
    BuildRequest request = requestFor(temp, "store/x", true);
    request.cmake.version = "3.24";
    request.ignoresWarningErrors = true;

    const auto built = buildAndInstall(request);

    ASSERT_TRUE(built.has_value());
    EXPECT_NE(built->value_or("").find(": warning: "), std::string::npos) << built->value_or("");
    request.ignoresWarningErrors = false;
    EXPECT_NE(outputOfFailure(request, BuildPhase::Build).find("-Werror"), std::string::npos);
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
 * uses it is not compiled again. The second build is in another second, as
 * ranlib writes times in seconds.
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

    std::this_thread::sleep_for(std::chrono::seconds{ 1 });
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
 * Compilers are asked for English, as their warnings are counted.
 */
TEST(CmakeBuildTest, AsksCompilersForEnglish)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", "file(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/x.h \"// $ENV{LANGUAGE}\")\n");
    const ScopedVariable language{ "LANGUAGE", "ja" };
    const BuildRequest request = requestFor(temp, "store/x", true);

    ASSERT_TRUE(buildAndInstall(request).has_value());

    EXPECT_EQ(temp.readFile(installDirectory(request.directory) / "include/x.h"), "// C");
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
    const GitTestRepository repository{ temp.path() };

    const auto built = buildAndInstall(requestFor(temp, "store/x", true));

    EXPECT_TRUE(built.has_value());
}

namespace {

/**
 * The commands of a project that fetches the directory y of @p temp with
 * FetchContent, and installs the header fetched.h when it has it.
 */
std::string fetchingIfItCan(const TempDirectory& temp)
{
    temp.writeFile("y/y.h", "");
    return "cmake_policy(VERSION 3.15)\n"
           "include(FetchContent)\n"
           "FetchContent_Declare(y DOWNLOAD_COMMAND ${CMAKE_COMMAND} -E copy_directory \""
           + (temp.path() / "y").string()
           + "\" <SOURCE_DIR>)\n"
             "FetchContent_MakeAvailable(y)\n"
             "if(EXISTS ${y_SOURCE_DIR}/y.h)\n"
             "install(FILES ${y_SOURCE_DIR}/y.h DESTINATION include)\n"
             "endif()\n";
}

}  // namespace

/**
 * A copy built offline without what it could not fetch is built again by the
 * next request that is online, and by no other after it.
 */
TEST(CmakeBuildTest, CompletesACopyBuiltOfflineOnceOnline)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", fetchingIfItCan(temp));
    BuildRequest request = requestFor(temp, "store/x", true);
    request.offline = true;
    ASSERT_TRUE(buildAndInstall(request).has_value());
    const std::filesystem::path header = installDirectory(request.directory) / "include/y.h";
    EXPECT_FALSE(std::filesystem::exists(header));
    EXPECT_TRUE(isInstalled(request));

    request.offline = false;
    EXPECT_FALSE(isInstalled(request));
    ASSERT_TRUE(buildAndInstall(request).has_value());
    EXPECT_TRUE(std::filesystem::exists(header));
    EXPECT_TRUE(isInstalled(request));
}

/**
 * A build that goes on returns what the builds before it wrote as well, and
 * one that starts from nothing does not.
 */
TEST(CmakeBuildTest, ReturnsWhatTheBuildsItGoesOnFromWrote)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", "add_compile_options(-Wall)\n");
    temp.writeFile("store/x/x.cpp", "int x() { int unused; return 1; }\n");
    BuildRequest request = requestFor(temp, "store/x", true);
    const auto warningsIn = [](const auto& built) {
        const std::string written = built.value_or(std::nullopt).value_or("");
        return std::ranges::distance(written | std::views::split(std::string_view{ ": warning: " })) - 1;
    };
    request.offline = true;
    ASSERT_EQ(warningsIn(buildAndInstall(request)), 1);

    request.offline = false;
    EXPECT_EQ(warningsIn(buildAndInstall(request)), 1);

    request.arguments = { "-DX=1" };
    EXPECT_EQ(warningsIn(buildAndInstall(request)), 1);
}

/**
 * A copy built offline is not taken for complete when building it online
 * fails.
 */
TEST(CmakeBuildTest, LeavesACopyUnfinishedWhenItCannotBeBuiltOnline)
{
    const TempDirectory temp;
    writeProject(temp, "store/x", fetchingIfItCan(temp) + "if(EXISTS ${y_SOURCE_DIR}/y.h)\nadd_custom_target(broken ALL COMMAND ${CMAKE_COMMAND} -E false)\nendif()\n");
    BuildRequest request = requestFor(temp, "store/x", true);
    request.offline = true;
    ASSERT_TRUE(buildAndInstall(request).has_value());

    request.offline = false;
    EXPECT_FALSE(buildAndInstall(request).has_value());

    EXPECT_FALSE(isInstalled(request));
}

/**
 * A request with other arguments is built from nothing, but offline with what
 * was fetched for the same source, and without what was for another.
 */
TEST(CmakeBuildTest, KeepsWhatWasFetchedForTheSameSourceOffline)
{
    const TempDirectory temp;
    const std::string commands = fetchingIfItCan(temp);
    writeProject(temp, "store/x", commands);
    writeProject(temp, "store/other", commands);
    BuildRequest request = requestFor(temp, "store/x", true);
    const std::filesystem::path header = installDirectory(request.directory) / "include/y.h";
    ASSERT_TRUE(buildAndInstall(request).has_value());

    request.offline = true;
    request.arguments = { "-DOTHER=1" };
    ASSERT_TRUE(buildAndInstall(request).has_value());
    EXPECT_TRUE(std::filesystem::exists(header));

    BuildRequest other = requestFor(temp, "store/other", true);
    other.offline = true;
    ASSERT_TRUE(buildAndInstall(other).has_value());
    EXPECT_FALSE(std::filesystem::exists(header));
}

/**
 * A library goes to the install directory although the project declares where
 * libraries go as a path, which CMake would take from where it runs.
 */
TEST(CmakeBuildTest, InstallsWhereAProjectDeclaresThePathOfItsLibraries)
{
    const TempDirectory temp;
    writeProject(temp, "x", "set(CMAKE_INSTALL_LIBDIR lib CACHE PATH \"\")\ninstall(FILES x.h DESTINATION ${CMAKE_INSTALL_LIBDIR})\n");
    const BuildRequest request = requestFor(temp, "x", false);

    ASSERT_TRUE(buildAndInstall(request).has_value());

    EXPECT_TRUE(std::filesystem::exists(installDirectory(request.directory) / "lib/x.h"));
}

/**
 * A build program that moved has the project built from nothing with the one
 * there is.
 */
TEST(CmakeBuildTest, BuildsWithABuildProgramThatMoved)
{
    const TempDirectory temp;
    writeProject(temp, "x");
    BuildRequest request = requestFor(temp, "x", false);
    const std::filesystem::path program = request.generator.program;
    request.generator.program = temp.path() / "moved" / program.filename();
    std::filesystem::create_directory(temp.path() / "moved");
    std::filesystem::create_symlink(program, request.generator.program);
    ASSERT_TRUE(buildAndInstall(request).has_value());

    std::filesystem::remove(request.generator.program);
    request.generator.program = program;

    EXPECT_TRUE(buildAndInstall(request).has_value());
}

/**
 * A git that a project runs does not act on the repository the environment
 * names.
 */
TEST(CmakeBuildTest, KeepsGitFromTheRepositoryOfTheEnvironment)
{
    const TempDirectory temp;
    writeProject(temp, "x", "execute_process(COMMAND git rev-parse --git-dir OUTPUT_FILE ${CMAKE_BINARY_DIR}/found ERROR_QUIET)\n");
    const GitTestRepository repository{ temp.path() / "mine" };
    const ScopedVariable named{ "GIT_DIR", (temp.path() / "mine/.git").string() };
    const BuildRequest request = requestFor(temp, "x", false);

    ASSERT_TRUE(buildAndInstall(request).has_value());

    EXPECT_EQ(temp.readFile(binaryDirectory(request.directory) / "found").find("mine"), std::string::npos);
}

/**
 * Builds asked for at once in one directory each end with it installed.
 */
TEST(CmakeBuildTest, BuildsOneAtATimeInADirectory)
{
    const TempDirectory temp;
    writeProject(temp, "x");
    const BuildRequest request = requestFor(temp, "x", false);
    std::vector<std::future<bool>> builds;
    for (int i = 0; i < 4; ++i) {
        builds.push_back(std::async(std::launch::async, [&request] {
            return buildAndInstall(request).has_value();
        }));
    }

    for (std::future<bool>& build : builds) {
        EXPECT_TRUE(build.get());
    }
    EXPECT_TRUE(std::filesystem::exists(installDirectory(request.directory) / "lib/libx.a"));
}

/**
 * Offline, what a project fetches with FetchContent is not fetched; online
 * again it is, though CMake had configured the project without it, and what
 * was fetched then serves offline.
 */
TEST(CmakeBuildTest, FetchesNothingOffline)
{
    const TempDirectory temp;
    temp.writeFile("y/y.h", "");
    // From the policies of 3.30 on, CMake stops where it cannot fetch.
    const std::string fetch = "cmake_policy(VERSION 3.15)\n"
                              "include(FetchContent)\n"
                              "FetchContent_Declare(y DOWNLOAD_COMMAND ${CMAKE_COMMAND} -E copy_directory \""
                              + (temp.path() / "y").string() + "\" <SOURCE_DIR>)\n"
                                                               "FetchContent_MakeAvailable(y)\n"
                                                               "file(WRITE ${CMAKE_BINARY_DIR}/z.cpp \"#include <y.h>\\n\")\n"
                                                               "add_library(z STATIC ${CMAKE_BINARY_DIR}/z.cpp)\n"
                                                               "target_include_directories(z PRIVATE ${y_SOURCE_DIR})\n";
    writeProject(temp, "x", fetch);
    BuildRequest request = requestFor(temp, "x", false);
    request.offline = true;
    outputOfFailure(request, BuildPhase::Build);

    request.offline = false;
    EXPECT_TRUE(buildAndInstall(request).has_value());

    request.offline = true;
    EXPECT_TRUE(buildAndInstall(request).has_value());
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
    EXPECT_EQ(findGenerator({ temp.path() }), (Generator{ .name = "Unix Makefiles", .program = temp.path() / "make" }));
    temp.writeScript("ninja", "");
    EXPECT_EQ(findGenerator({ temp.path() }), (Generator{ .name = "Ninja", .program = temp.path() / "ninja" }));
}
