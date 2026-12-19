#include "unit/cmake/CmakeProject.h"

#include "cmake/CmakeBuild.h"
#include "cmake/ConfigureCommand.h"
#include "support/GitTestRepository.h"
#include "support/TempDirectory.h"
#include "tool/ExternalTool.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace scrap::CmakeTest {

namespace {

/**
 * The program named @p name on PATH, failing the test without one.
 */
std::filesystem::path program(const std::string_view name)
{
    const auto found = Tool::findTool(name, TestSupport::directoriesOfPath());
    EXPECT_TRUE(found.has_value()) << name;
    return found.value_or(std::filesystem::path{});
}

}  // namespace

void writeProject(const TestSupport::TempDirectory& temp, const std::string& directory, const std::string& commands)
{
    temp.writeFile(directory + "/CMakeLists.txt",
                   "cmake_minimum_required(VERSION 3.15...3.31)\nproject(x CXX)\n" + commands
                       + "add_library(x x.cpp)\ninstall(TARGETS x ARCHIVE DESTINATION \"${CMAKE_INSTALL_PREFIX}/lib\")\ninstall(FILES x.h DESTINATION include)\n");
    temp.writeFile(directory + "/x.cpp", "int x() { return 1; }\n");
    temp.writeFile(directory + "/x.h", "int x();\n");
}

Cmake::BuildRequest requestFor(const TestSupport::TempDirectory& temp, const std::string& source, const bool copied)
{
    const std::filesystem::path root = temp.path() / source;
    return Cmake::BuildRequest{ .cmake = { .name = "cmake", .program = program("cmake"), .version = "1" },
                                .generator = Cmake::findGenerator(TestSupport::directoriesOfPath()).value_or(Cmake::Generator{}),
                                .tools = { .cCompiler = SCRAP_TEST_CC, .cxxCompiler = SCRAP_TEST_CXX, .archiver = program("ar"), .cArguments = {}, .cxxArguments = {}, .linkArguments = {}, .runtimeLibraryDirectories = {} },
                                .source = { .root = root, .copied = copied ? std::optional{ root } : std::nullopt },
                                .directory = temp.path() / "deps/x",
                                .buildType = "Debug",
                                .arguments = {},
                                .parallelism = 2,
                                .offline = false,
                                .ignoresWarningErrors = false };
}

}  // namespace scrap::CmakeTest
