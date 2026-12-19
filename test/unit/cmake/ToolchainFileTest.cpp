#include "cmake/ToolchainFile.h"

#include <gtest/gtest.h>

using namespace scrap::Cmake;

namespace {

/**
 * The tools of a system, which need no arguments.
 */
BuildTools systemTools()
{
    return BuildTools{ .cCompiler = "/usr/bin/cc", .cxxCompiler = "/usr/bin/c++", .archiver = "/usr/bin/ar", .cArguments = {}, .cxxArguments = {}, .linkArguments = {}, .runtimeLibraryDirectories = {} };
}

}  // namespace

/**
 * Tools that need no arguments are named and nothing is added.
 */
TEST(ToolchainFileTest, NamesTheTools)
{
    EXPECT_EQ(renderToolchainFile(systemTools()),
              "set(CMAKE_C_COMPILER \"/usr/bin/cc\")\n"
              "set(CMAKE_CXX_COMPILER \"/usr/bin/c++\")\n"
              "set(CMAKE_AR \"/usr/bin/ar\" CACHE FILEPATH \"\")\n");
}

/**
 * Arguments are added as options: those of one language to its sources, and
 * the runtime libraries before what every link is given.
 */
TEST(ToolchainFileTest, AddsTheArgumentsAsOptions)
{
    BuildTools tools = systemTools();
    tools.cArguments = { "-isysroot", "/sdk" };
    tools.cxxArguments = { "-stdlib=libc++", "-isysroot", "/sdk" };
    tools.linkArguments = { "-fuse-ld=lld" };
    tools.runtimeLibraryDirectories = { "/t/lib" };

    const std::string text = renderToolchainFile(tools);

    EXPECT_TRUE(text.ends_with(
        "add_compile_options(\"\\$<\\$<COMPILE_LANGUAGE:C>:SHELL:'-isysroot' '/sdk'>\")\n"
        "add_compile_options(\"\\$<\\$<COMPILE_LANGUAGE:CXX>:SHELL:'-stdlib=libc++' '-isysroot' '/sdk'>\")\n"
        "add_link_options(\"SHELL:'-L' '/t/lib' '-Xlinker' '-rpath' '-Xlinker' '/t/lib' '-fuse-ld=lld'\")\n"))
        << text;
}

/**
 * What CMake, its generator expressions or a shell would read in a path is
 * written to stand for itself.
 */
TEST(ToolchainFileTest, KeepsWhatCmakeWouldRead)
{
    BuildTools tools = systemTools();
    tools.cxxCompiler = R"(/a "b"\$c/c++)";
    tools.cxxArguments = { "-Dx=it's a>b,c" };

    const std::string text = renderToolchainFile(tools);

    EXPECT_NE(text.find(R"(set(CMAKE_CXX_COMPILER "/a \"b\"\\\$c/c++"))"), std::string::npos) << text;
    EXPECT_NE(text.find(R"(SHELL:'-Dx=it'\\''s a\$<ANGLE-R>b\$<COMMA>c'>)"), std::string::npos) << text;
}
