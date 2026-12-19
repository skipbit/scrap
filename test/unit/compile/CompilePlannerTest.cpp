#include "compile/CompilePlanner.h"

#include "compile/BuildProfile.h"
#include "compile/CompileCommand.h"
#include "compile/CompilerDriver.h"
#include "compile/LinkCommand.h"
#include "project/LanguageStandard.h"
#include "project/Manifest.h"
#include "project/SourceCollector.h"
#include "toolchain/CompilerIdentity.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace scrap::Compile;
using scrap::Project::CStandard;
using scrap::Project::DependencyPlacement;
using scrap::Project::LanguageStandard;
using scrap::Project::LibraryName;
using scrap::Project::Target;
using scrap::Project::TargetKind;
using scrap::Project::TargetSettings;
using scrap::Project::TargetSources;
using scrap::Toolchain::CompilerFamily;
using scrap::Toolchain::CompilerIdentity;

namespace {

const std::filesystem::path ProjectRoot = "/home/me/hello";
const std::filesystem::path Compiler = "/usr/bin/c++";
const CompilerIdentity Gcc13{ .family = CompilerFamily::Gcc, .version = { .major = 13, .minor = 3, .patch = 0 } };

BuildSettings settingsFor(const CompilerIdentity& identity,
                          LanguageStandard standard = LanguageStandard::Cxx23,
                          const std::filesystem::path& buildDirectory = "build/debug",
                          BuildProfile profile = BuildProfile::Debug)
{
    return BuildSettings{ .projectRoot = ProjectRoot,
                          .buildDirectory = buildDirectory,
                          .cxx = CxxCompileSettings{ .compiler = Compiler, .driver = CompilerDriver{ identity }, .standard = standard, .arguments = {} },
                          .profile = profile,
                          .runtimeLibraryDirectories = {},
                          .linkArguments = {} };
}

TargetSources targetWithSources(TargetKind kind, const char* name, const char* entryPoint, std::vector<std::filesystem::path> sources)
{
    return TargetSources{ .target = Target{ .kind = kind, .name = name, .source = entryPoint }, .sources = std::move(sources), .uses = {}, .links = {}, .dependency = std::nullopt, .prebuiltLibraries = {} };
}

TargetSources executableWithSources(const char* name, const char* entryPoint, std::vector<std::filesystem::path> sources)
{
    return targetWithSources(TargetKind::Executable, name, entryPoint, std::move(sources));
}

/**
 * An executable built from its entry point alone that uses the library
 * @p library and links it.
 */
TargetSources executableUsing(const char* name, const char* entryPoint, const char* library)
{
    TargetSources executable = executableWithSources(name, entryPoint, { entryPoint });
    executable.uses = { LibraryName{ .dependency = {}, .target = library } };
    executable.links = executable.uses;
    return executable;
}

/**
 * A library whose own settings and public ones each hold one of every kind,
 * told apart by name, beside an executable that has settings of its own.
 */
std::vector<TargetSources> executableAndLibraryWithSettings()
{
    TargetSources app = executableUsing("app", "src/main.cpp", "core");
    app.target.settings = TargetSettings{
        .includeDirectories = { "app-inc" }, .defines = { "APP" }, .compileFlags = { "-app" }, .cCompileFlags = {}, .cxxCompileFlags = {}, .linkFlags = { "-lapp" }
    };
    TargetSources core = targetWithSources(TargetKind::Library, "core", "", { "src/core.cpp" });
    core.target.settings = TargetSettings{ .includeDirectories = { "own-inc" }, .defines = { "OWN" }, .compileFlags = { "-own" }, .cCompileFlags = {}, .cxxCompileFlags = {}, .linkFlags = {} };
    core.target.publicSettings = TargetSettings{
        .includeDirectories = { "pub-inc" }, .defines = { "PUB=1" }, .compileFlags = { "-pub" }, .cCompileFlags = {}, .cxxCompileFlags = {}, .linkFlags = { "-lpub" }
    };
    return { std::move(app), std::move(core) };
}

std::vector<std::filesystem::path> outputsOf(const std::vector<CompileCommand>& commands)
{
    std::vector<std::filesystem::path> outputs;
    outputs.reserve(commands.size());
    for (const CompileCommand& command : commands) {
        outputs.push_back(command.output);
    }
    return outputs;
}

}  // namespace

/**
 * A command runs in the project root and names the source and the object file
 * relative to it, so diagnostics and __FILE__ carry the short path. It builds
 * for debugging, with the common warnings on and colour kept in diagnostics,
 * and lists what it read beside the object file.
 */
TEST(CompilePlannerTest, CompilesASourceFromTheProjectRoot)
{
    const auto commands = planCompileCommands(settingsFor(Gcc13), { executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].target, "hello");
    EXPECT_EQ(commands[0].directory, ProjectRoot);
    EXPECT_EQ(commands[0].file, "src/main.cpp");
    EXPECT_EQ(commands[0].output, "build/debug/obj/hello/src/main.cpp.o");
    EXPECT_EQ(commands[0].dependencyFile, "build/debug/obj/hello/src/main.cpp.o.d");
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "-std=c++23",
                                         "-g",
                                         "-O0",
                                         "-Wall",
                                         "-Wextra",
                                         "-Wpedantic",
                                         "-fdiagnostics-color=always",
                                         "-I",
                                         "include",
                                         "-MD",
                                         "-MF",
                                         "build/debug/obj/hello/src/main.cpp.o.d",
                                         "-c",
                                         "src/main.cpp",
                                         "-o",
                                         "build/debug/obj/hello/src/main.cpp.o" }));
}

/**
 * A release build is optimised, leaves assertions and debugging information
 * out, and keeps the warnings of a debug build.
 */
/**
 * The compile arguments the toolchain needs come after the options scrap
 * chooses and before those of the target, as written.
 */
TEST(CompilePlannerTest, CompilesWithTheArgumentsTheToolchainNeeds)
{
    BuildSettings settings = settingsFor(Gcc13);
    settings.cxx.arguments = { "-stdlib=libc++", "-isysroot", "/sdk" };

    const auto commands = planCompileCommands(settings, { executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "-std=c++23",
                                         "-g",
                                         "-O0",
                                         "-Wall",
                                         "-Wextra",
                                         "-Wpedantic",
                                         "-fdiagnostics-color=always",
                                         "-stdlib=libc++",
                                         "-isysroot",
                                         "/sdk",
                                         "-I",
                                         "include",
                                         "-MD",
                                         "-MF",
                                         "build/debug/obj/hello/src/main.cpp.o.d",
                                         "-c",
                                         "src/main.cpp",
                                         "-o",
                                         "build/debug/obj/hello/src/main.cpp.o" }));
}

/**
 * A C source is compiled by the C compiler with the C standard and the
 * arguments given for C, in place of the toolchain's compile arguments,
 * which choose a C++ library. A C++ source beside it is compiled as before.
 */
TEST(CompilePlannerTest, CompilesACSourceWithTheCCompiler)
{
    BuildSettings settings = settingsFor(Gcc13);
    settings.cxx.arguments = { "-stdlib=libc++", "-isysroot", "/sdk" };
    settings.c = CCompileSettings{ .compiler = "/usr/bin/cc", .driver = CompilerDriver{ Gcc13 }, .standard = CStandard::C11, .arguments = { "-isysroot", "/sdk" } };

    const auto commands = planCompileCommands(settings, { executableWithSources("hello", "src/main.cpp", { "src/helper.c", "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 2);
    EXPECT_EQ(commands[0].file, "src/helper.c");
    EXPECT_EQ(commands[0].dependencyFile, "build/debug/obj/hello/src/helper.c.o.d");
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/cc",
                                         "-std=c11",
                                         "-g",
                                         "-O0",
                                         "-Wall",
                                         "-Wextra",
                                         "-Wpedantic",
                                         "-fdiagnostics-color=always",
                                         "-isysroot",
                                         "/sdk",
                                         "-I",
                                         "include",
                                         "-MD",
                                         "-MF",
                                         "build/debug/obj/hello/src/helper.c.o.d",
                                         "-c",
                                         "src/helper.c",
                                         "-o",
                                         "build/debug/obj/hello/src/helper.c.o" }));
    EXPECT_EQ(commands[1].arguments.front(), "/usr/bin/c++");
    EXPECT_EQ(commands[1].arguments[8], "-stdlib=libc++");
}

/**
 * Without C settings, a C source is compiled as a C++ source is.
 */
TEST(CompilePlannerTest, CompilesACSourceAsCxxWithoutCSettings)
{
    BuildSettings settings = settingsFor(Gcc13);
    settings.cxx.arguments = { "-stdlib=libc++" };

    const auto commands = planCompileCommands(settings, { executableWithSources("hello", "src/main.cpp", { "src/helper.c" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].arguments.front(), "/usr/bin/c++");
    EXPECT_EQ(commands[0].arguments[1], "-std=c++23");
    EXPECT_EQ(commands[0].arguments[8], "-stdlib=libc++");
    EXPECT_EQ(commands[0].dependencyFile, "build/debug/obj/hello/src/helper.c.o.d");
}

/**
 * A C compiler is given the options its own driver knows, whatever the C++
 * compiler takes.
 */
TEST(CompilePlannerTest, GivesAnUnknownCCompilerNoOptionItMightReject)
{
    BuildSettings settings = settingsFor(Gcc13);
    settings.c = CCompileSettings{ .compiler = "/opt/cc", .driver = CompilerDriver{ CompilerIdentity{} }, .standard = CStandard::C17, .arguments = {} };

    const auto commands = planCompileCommands(settings, { executableWithSources("hello", "src/main.c", { "src/main.c" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].dependencyFile, std::nullopt);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/opt/cc", "-std=c17", "-g", "-O0", "-Wall", "-Wextra", "-Wpedantic", "-I", "include", "-c", "src/main.c", "-o", "build/debug/obj/hello/src/main.c.o" }));
}

TEST(CompilePlannerTest, CompilesASourceForRelease)
{
    const auto commands = planCompileCommands(settingsFor(Gcc13, LanguageStandard::Cxx23, "build/release", BuildProfile::Release),
                                              { executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "-std=c++23",
                                         "-O3",
                                         "-DNDEBUG",
                                         "-Wall",
                                         "-Wextra",
                                         "-Wpedantic",
                                         "-fdiagnostics-color=always",
                                         "-I",
                                         "include",
                                         "-MD",
                                         "-MF",
                                         "build/release/obj/hello/src/main.cpp.o.d",
                                         "-c",
                                         "src/main.cpp",
                                         "-o",
                                         "build/release/obj/hello/src/main.cpp.o" }));
}

/**
 * A release build links as a debug build does.
 */
TEST(CompilePlannerTest, LinksForReleaseAsForDebug)
{
    const std::vector<TargetSources> targets{ executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) };

    const auto commands = planLinkCommands(settingsFor(Gcc13, LanguageStandard::Cxx23, "build/release", BuildProfile::Release), targets);

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++", "-fdiagnostics-color=always", "build/release/obj/hello/src/main.cpp.o", "-o", "build/release/bin/hello" }));
}

/**
 * The standard is the one the manifest states, spelled as the driver spells
 * it for the compiler.
 */
TEST(CompilePlannerTest, SpellsTheStandardAsTheDriverDoes)
{
    const CompilerIdentity clang16{ .family = CompilerFamily::Clang, .version = { .major = 16, .minor = 0, .patch = 6 } };

    const auto commands = planCompileCommands(settingsFor(clang16, LanguageStandard::Cxx23),
                                              { executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    ASSERT_GE(commands[0].arguments.size(), 2);
    EXPECT_EQ(commands[0].arguments[1], "-std=c++2b");
}

/**
 * A standard the compiler cannot build is still named, by its own name, so
 * the compilation database states the standard the manifest does.
 */
TEST(CompilePlannerTest, NamesAStandardTheCompilerCannotBuild)
{
    const auto commands = planCompileCommands(settingsFor(Gcc13, LanguageStandard::Cxx26),
                                              { executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    ASSERT_GE(commands[0].arguments.size(), 2);
    EXPECT_EQ(commands[0].arguments[1], "-std=c++26");
}

/**
 * A compiler of unknown family is given nothing it might reject beyond what
 * every build asks for.
 */
TEST(CompilePlannerTest, GivesAnUnknownCompilerNoOptionItMightReject)
{
    const auto commands
        = planCompileCommands(settingsFor(CompilerIdentity{}), { executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_FALSE(commands[0].dependencyFile.has_value());
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "-std=c++23",
                                         "-g",
                                         "-O0",
                                         "-Wall",
                                         "-Wextra",
                                         "-Wpedantic",
                                         "-I",
                                         "include",
                                         "-c",
                                         "src/main.cpp",
                                         "-o",
                                         "build/debug/obj/hello/src/main.cpp.o" }));
}

/**
 * A source two targets share is compiled once for each, into an object file
 * of its own, in the order the targets and their sources were given.
 */
TEST(CompilePlannerTest, CompilesASharedSourceOnceForEachTarget)
{
    const auto commands = planCompileCommands(settingsFor(Gcc13),
                                              { executableWithSources("app", "src/main.cpp", { "src/main.cpp", "src/shared.cpp" }),
                                                executableWithSources("tool", "src/tool.cpp", { "src/shared.cpp", "src/tool.cpp" }) });

    EXPECT_EQ(outputsOf(commands),
              (std::vector<std::filesystem::path>{ "build/debug/obj/app/src/main.cpp.o",
                                                   "build/debug/obj/app/src/shared.cpp.o",
                                                   "build/debug/obj/tool/src/shared.cpp.o",
                                                   "build/debug/obj/tool/src/tool.cpp.o" }));
    ASSERT_EQ(commands.size(), 4);
    EXPECT_EQ(commands[1].target, "app");
    EXPECT_EQ(commands[2].target, "tool");
}

/**
 * The object file mirrors the source's directories and keeps its extension, so
 * sources that share a stem stay apart.
 */
TEST(CompilePlannerTest, KeepsSourcesThatShareAStemApart)
{
    const auto commands = planCompileCommands(
        settingsFor(Gcc13),
        { executableWithSources("hello", "src/main.cpp", { "src/a/x.cpp", "src/b/x.cpp", "src/main.cpp", "src/x.cc" }) });

    EXPECT_EQ(outputsOf(commands),
              (std::vector<std::filesystem::path>{ "build/debug/obj/hello/src/a/x.cpp.o",
                                                   "build/debug/obj/hello/src/b/x.cpp.o",
                                                   "build/debug/obj/hello/src/main.cpp.o",
                                                   "build/debug/obj/hello/src/x.cc.o" }));
}

/**
 * An entry point outside src/ is compiled where it is, and its object file
 * mirrors that place.
 */
TEST(CompilePlannerTest, CompilesAnEntryPointOutsideTheSourceDirectory)
{
    const auto commands = planCompileCommands(settingsFor(Gcc13), { executableWithSources("gen", "tools/gen.cpp", { "tools/gen.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].file, "tools/gen.cpp");
    EXPECT_EQ(commands[0].output, "build/debug/obj/gen/tools/gen.cpp.o");
}

/**
 * Without a target there is nothing to compile or link.
 */
TEST(CompilePlannerTest, PlansNothingWithoutATarget)
{
    EXPECT_TRUE(planCompileCommands(settingsFor(Gcc13), {}).empty());
    EXPECT_TRUE(planLinkCommands(settingsFor(Gcc13), {}).empty());
}

/**
 * Object files and executables go below the build directory the caller
 * gives, so the database and the files it names cannot point at different
 * builds.
 */
TEST(CompilePlannerTest, WritesBelowTheBuildDirectoryGiven)
{
    const auto settings = settingsFor(Gcc13, LanguageStandard::Cxx23, "build/release");
    const std::vector<TargetSources> targets{ executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) };

    const auto compiles = planCompileCommands(settings, targets);
    const auto links = planLinkCommands(settings, targets);

    ASSERT_EQ(compiles.size(), 1);
    EXPECT_EQ(compiles[0].output, "build/release/obj/hello/src/main.cpp.o");
    EXPECT_EQ(compiles[0].arguments.back(), "build/release/obj/hello/src/main.cpp.o");
    ASSERT_EQ(links.size(), 1);
    EXPECT_EQ(links[0].output, "build/release/bin/hello");
}

/**
 * A declared entry point that starts with '-' reaches the compiler as a file,
 * never as an option.
 */
TEST(CompilePlannerTest, PassesASourceThatLooksLikeAnOptionAsAFile)
{
    const auto commands
        = planCompileCommands(settingsFor(Gcc13), { executableWithSources("x", "-fplugin=evil.so", { "-fplugin=evil.so" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].file, "./-fplugin=evil.so");
    EXPECT_EQ(commands[0].output, "build/debug/obj/x/-fplugin=evil.so.o");
    ASSERT_GE(commands[0].arguments.size(), 4);
    EXPECT_EQ(commands[0].arguments[commands[0].arguments.size() - 4], "-c");
    EXPECT_EQ(commands[0].arguments[commands[0].arguments.size() - 3], "./-fplugin=evil.so");
}

/**
 * A declared entry point that starts with '@' reaches the compiler as a
 * file, never as the file of options that an argument starting with '@'
 * otherwise names.
 */
TEST(CompilePlannerTest, PassesASourceThatLooksLikeAFileOfOptionsAsAFile)
{
    const auto commands = planCompileCommands(settingsFor(Gcc13), { executableWithSources("x", "@options.cpp", { "@options.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].file, "./@options.cpp");
    EXPECT_EQ(commands[0].output, "build/debug/obj/x/@options.cpp.o");
    ASSERT_GE(commands[0].arguments.size(), 4);
    EXPECT_EQ(commands[0].arguments[commands[0].arguments.size() - 3], "./@options.cpp");
}

/**
 * An executable is linked in the project root from the object files its
 * sources compile to, in the same order, into bin/ below the build directory.
 */
TEST(CompilePlannerTest, LinksTheObjectFilesOfAnExecutable)
{
    const auto commands
        = planLinkCommands(settingsFor(Gcc13), { executableWithSources("hello", "src/main.cpp", { "src/main.cpp", "src/util.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].target, "hello");
    EXPECT_EQ(commands[0].directory, ProjectRoot);
    EXPECT_EQ(commands[0].output, "build/debug/bin/hello");
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "-fdiagnostics-color=always",
                                         "build/debug/obj/hello/src/main.cpp.o",
                                         "build/debug/obj/hello/src/util.cpp.o",
                                         "-o",
                                         "build/debug/bin/hello" }));
}

/**
 * Each runtime library directory is searched for libraries and embedded in
 * an executable as a run-time search path, in order and whole, even with a
 * comma in it; a library is archived without one.
 */
TEST(CompilePlannerTest, EmbedsTheRuntimeLibraryDirectoriesInAnExecutable)
{
    BuildSettings settings = settingsFor(CompilerIdentity{});
    settings.runtimeLibraryDirectories = { "/home/me/.scrap/gcc/lib64", "/home/me/.scrap/a,b" };

    const auto commands = planLinkCommands(settings,
                                           { executableUsing("hello", "src/main.cpp", "core"),
                                             targetWithSources(TargetKind::Library, "core", "", { "src/core.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "-L",
                                         "/home/me/.scrap/gcc/lib64",
                                         "-Xlinker",
                                         "-rpath",
                                         "-Xlinker",
                                         "/home/me/.scrap/gcc/lib64",
                                         "-L",
                                         "/home/me/.scrap/a,b",
                                         "-Xlinker",
                                         "-rpath",
                                         "-Xlinker",
                                         "/home/me/.scrap/a,b",
                                         "build/debug/obj/hello/src/main.cpp.o",
                                         "build/debug/lib/libcore.a",
                                         "-o",
                                         "build/debug/bin/hello" }));
}

/**
 * The link arguments the toolchain needs come after its runtime library
 * directories and before the objects, as written; a library is archived
 * without them.
 */
TEST(CompilePlannerTest, LinksWithTheArgumentsTheToolchainNeeds)
{
    BuildSettings settings = settingsFor(CompilerIdentity{});
    settings.runtimeLibraryDirectories = { "/home/me/.scrap/llvm/lib" };
    settings.linkArguments = { "-stdlib=libc++", "-fuse-ld=lld" };

    const auto commands = planLinkCommands(settings,
                                           { executableUsing("hello", "src/main.cpp", "core"),
                                             targetWithSources(TargetKind::Library, "core", "", { "src/core.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "-L",
                                         "/home/me/.scrap/llvm/lib",
                                         "-Xlinker",
                                         "-rpath",
                                         "-Xlinker",
                                         "/home/me/.scrap/llvm/lib",
                                         "-stdlib=libc++",
                                         "-fuse-ld=lld",
                                         "build/debug/obj/hello/src/main.cpp.o",
                                         "build/debug/lib/libcore.a",
                                         "-o",
                                         "build/debug/bin/hello" }));
}

/**
 * The executable of a target is where its link command writes it.
 */
TEST(CompilePlannerTest, NamesTheExecutableTheLinkWrites)
{
    const auto commands = planLinkCommands(settingsFor(Gcc13), { executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(executableFile("build/debug", "hello"), "build/debug/bin/hello");
    EXPECT_EQ(executableFile(settingsFor(Gcc13).buildDirectory, "hello"), commands[0].output);
}

/**
 * Each executable links the object files compiled for it, including those of
 * a source it shares with another.
 */
TEST(CompilePlannerTest, LinksEachExecutableFromItsOwnObjectFiles)
{
    const auto commands = planLinkCommands(settingsFor(Gcc13),
                                           { executableWithSources("app", "src/main.cpp", { "src/main.cpp", "src/shared.cpp" }),
                                             executableWithSources("tool", "src/tool.cpp", { "src/shared.cpp", "src/tool.cpp" }) });

    ASSERT_EQ(commands.size(), 2);
    EXPECT_EQ(commands[0].output, "build/debug/bin/app");
    EXPECT_EQ(commands[0].arguments[2], "build/debug/obj/app/src/main.cpp.o");
    EXPECT_EQ(commands[0].arguments[3], "build/debug/obj/app/src/shared.cpp.o");
    EXPECT_EQ(commands[1].output, "build/debug/bin/tool");
    EXPECT_EQ(commands[1].arguments[2], "build/debug/obj/tool/src/shared.cpp.o");
    EXPECT_EQ(commands[1].arguments[3], "build/debug/obj/tool/src/tool.cpp.o");
}

/**
 * A library is not linked into anything of its own, and each executable
 * links it after its own object files.
 */
TEST(CompilePlannerTest, LinksTheLibraryIntoEachExecutable)
{
    const auto commands = planLinkCommands(settingsFor(CompilerIdentity{}),
                                           { executableUsing("app", "src/main.cpp", "core"),
                                             executableUsing("tool", "src/tool.cpp", "core"),
                                             targetWithSources(TargetKind::Library, "core", "", { "src/core.cpp" }) });

    ASSERT_EQ(commands.size(), 2);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{
                  "/usr/bin/c++", "build/debug/obj/app/src/main.cpp.o", "build/debug/lib/libcore.a", "-o", "build/debug/bin/app" }));
    EXPECT_EQ(commands[0].inputs, (std::vector<std::filesystem::path>{ "build/debug/obj/app/src/main.cpp.o", "build/debug/lib/libcore.a" }));
    EXPECT_EQ(commands[1].target, "tool");
    EXPECT_EQ(commands[1].arguments[2], "build/debug/lib/libcore.a");
}

/**
 * A library is archived from the object files compiled for it, in the
 * order of its sources, and executables are not archived.
 */
TEST(CompilePlannerTest, ArchivesTheLibraryFromItsObjectFiles)
{
    const auto commands = planArchiveCommands(settingsFor(Gcc13),
                                              "/usr/bin/ar",
                                              { executableWithSources("app", "src/main.cpp", { "src/main.cpp" }),
                                                targetWithSources(TargetKind::Library, "core", "", { "src/a.cpp", "src/b.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].target, "core");
    EXPECT_EQ(commands[0].directory, settingsFor(Gcc13).projectRoot);
    EXPECT_EQ(commands[0].output, "build/debug/lib/libcore.a");
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{
                  "/usr/bin/ar", "rcs", "build/debug/lib/libcore.a", "build/debug/obj/core/src/a.cpp.o", "build/debug/obj/core/src/b.cpp.o" }));
    EXPECT_EQ(commands[0].inputs, (std::vector<std::filesystem::path>{ "build/debug/obj/core/src/a.cpp.o", "build/debug/obj/core/src/b.cpp.o" }));
}

/**
 * The library of a target is where its archive command writes it.
 */
TEST(CompilePlannerTest, NamesTheLibraryTheArchiveWrites)
{
    EXPECT_EQ(libraryFile("build/release", "core"), "build/release/lib/libcore.a");
}

/**
 * A compiler of unknown family links without the colour option.
 */
TEST(CompilePlannerTest, LinksWithoutColorForAnUnknownCompiler)
{
    const auto commands
        = planLinkCommands(settingsFor(CompilerIdentity{}), { executableWithSources("hello", "src/main.cpp", { "src/main.cpp" }) });

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++", "build/debug/obj/hello/src/main.cpp.o", "-o", "build/debug/bin/hello" }));
}

/**
 * A compilation takes the settings after the shared options, grouped by
 * kind: the target's own, then the public ones of the library it uses.
 */
TEST(CompilePlannerTest, CompilesAnExecutableWithItsSettingsAndThePublicOnesOfItsLibrary)
{
    const auto commands = planCompileCommands(settingsFor(CompilerIdentity{}), executableAndLibraryWithSettings());

    ASSERT_EQ(commands.size(), 2);
    EXPECT_EQ(commands[0].target, "app");
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "-std=c++23",
                                         "-g",
                                         "-O0",
                                         "-Wall",
                                         "-Wextra",
                                         "-Wpedantic",
                                         "-I",
                                         "include",
                                         "-I",
                                         "app-inc",
                                         "-I",
                                         "pub-inc",
                                         "-DAPP",
                                         "-DPUB=1",
                                         "-app",
                                         "-pub",
                                         "-c",
                                         "src/main.cpp",
                                         "-o",
                                         "build/debug/obj/app/src/main.cpp.o" }));
    EXPECT_EQ(commands[0].searchedDirectories, (std::vector<std::filesystem::path>{ "include", "app-inc", "pub-inc" }));
}

/**
 * A library is compiled with its own settings and its public ones.
 */
TEST(CompilePlannerTest, CompilesALibraryWithItsOwnSettingsAndItsPublicOnes)
{
    const auto commands = planCompileCommands(settingsFor(CompilerIdentity{}), executableAndLibraryWithSettings());

    ASSERT_EQ(commands.size(), 2);
    EXPECT_EQ(commands[1].target, "core");
    const std::vector<std::string> added(commands[1].arguments.begin() + 9, commands[1].arguments.end() - 4);
    EXPECT_EQ(added, (std::vector<std::string>{ "-I", "own-inc", "-I", "pub-inc", "-DOWN", "-DPUB=1", "-own", "-pub" }));
    EXPECT_EQ(commands[1].searchedDirectories, (std::vector<std::filesystem::path>{ "include", "own-inc", "pub-inc" }));
}

/**
 * The compile flags for one language alone reach the sources of that
 * language and no other, after the compile flags both take, each kind in
 * the order of the target's own and then the public ones of its library.
 */
TEST(CompilePlannerTest, CompilesEachSourceWithTheCompileFlagsOfItsLanguage)
{
    std::vector<TargetSources> targets = executableAndLibraryWithSettings();
    targets[0].sources = { "src/helper.c", "src/main.cpp" };
    targets[0].target.settings.cCompileFlags = { "-app-c" };
    targets[0].target.settings.cxxCompileFlags = { "-app-cpp" };
    targets[1].target.settings.cxxCompileFlags = { "-own-cpp" };
    targets[1].target.publicSettings.cCompileFlags = { "-pub-c" };
    targets[1].target.publicSettings.cxxCompileFlags = { "-pub-cpp" };
    BuildSettings settings = settingsFor(CompilerIdentity{});
    settings.c = CCompileSettings{ .compiler = "/usr/bin/cc", .driver = CompilerDriver{ CompilerIdentity{} }, .standard = CStandard::C17, .arguments = {} };

    const auto commands = planCompileCommands(settings, targets);

    ASSERT_EQ(commands.size(), 3);
    ASSERT_EQ(commands[0].file, "src/helper.c");
    const std::vector<std::string> cTail(commands[0].arguments.end() - 8, commands[0].arguments.end());
    EXPECT_EQ(cTail, (std::vector<std::string>{ "-app", "-pub", "-app-c", "-pub-c", "-c", "src/helper.c", "-o", "build/debug/obj/app/src/helper.c.o" }));
    ASSERT_EQ(commands[1].file, "src/main.cpp");
    const std::vector<std::string> cxxTail(commands[1].arguments.end() - 8, commands[1].arguments.end());
    EXPECT_EQ(cxxTail, (std::vector<std::string>{ "-app", "-pub", "-app-cpp", "-pub-cpp", "-c", "src/main.cpp", "-o", "build/debug/obj/app/src/main.cpp.o" }));
    const std::vector<std::string> libraryTail(commands[2].arguments.end() - 8, commands[2].arguments.end());
    EXPECT_EQ(libraryTail, (std::vector<std::string>{ "-own", "-pub", "-own-cpp", "-pub-cpp", "-c", "src/core.cpp", "-o", "build/debug/obj/core/src/core.cpp.o" }));
}

/**
 * An executable links with its own link flags, then the public ones of its
 * library, after the archive.
 */
TEST(CompilePlannerTest, LinksAnExecutableWithItsLinkFlagsAndThePublicOnesOfItsLibrary)
{
    const auto commands = planLinkCommands(settingsFor(CompilerIdentity{}), executableAndLibraryWithSettings());

    ASSERT_EQ(commands.size(), 1);
    EXPECT_EQ(commands[0].arguments,
              (std::vector<std::string>{ "/usr/bin/c++",
                                         "build/debug/obj/app/src/main.cpp.o",
                                         "build/debug/lib/libcore.a",
                                         "-lapp",
                                         "-lpub",
                                         "-o",
                                         "build/debug/bin/app" }));
}

/**
 * An include directory that looks like an option or a file of options is
 * passed as a directory, and named so among the directories searched, and a
 * define is joined to -D so it cannot stand on its own.
 */
TEST(CompilePlannerTest, PassesSettingsThatLookLikeOptionsAsWhatTheyAre)
{
    TargetSources app = executableWithSources("app", "src/main.cpp", { "src/main.cpp" });
    app.target.settings = TargetSettings{ .includeDirectories = { "-inc", "@inc" }, .defines = { "@opts" }, .compileFlags = {}, .cCompileFlags = {}, .cxxCompileFlags = {}, .linkFlags = {} };

    const auto commands = planCompileCommands(settingsFor(CompilerIdentity{}), { app });

    ASSERT_EQ(commands.size(), 1);
    const std::vector<std::string> added(commands[0].arguments.begin() + 9, commands[0].arguments.end() - 4);
    EXPECT_EQ(added, (std::vector<std::string>{ "-I", "./-inc", "-I", "./@inc", "-D@opts" }));
    EXPECT_EQ(commands[0].searchedDirectories, (std::vector<std::filesystem::path>{ "include", "./-inc", "./@inc" }));
}

namespace {

/**
 * An executable of the project that uses and links the library of the
 * dependency mylib at ../mylib, whose project states C++17 and settings of
 * every place.
 */
std::vector<TargetSources> executableUsingADependency()
{
    TargetSources mylib = targetWithSources(TargetKind::Library, "mylib", "", { "src/m.cpp" });
    mylib.target.settings.includeDirectories = { "private" };
    mylib.target.publicSettings.includeDirectories = { "public" };
    mylib.target.publicSettings.linkFlags = { "-lm" };
    mylib.dependency = DependencyPlacement{ .name = "mylib", .root = "../mylib", .standard = LanguageStandard::Cxx17, .cStandard = CStandard::C11, .takesStandardsOfDeclarer = false, .isFetched = false };
    TargetSources app = executableUsing("app", "src/main.cpp", "mylib");
    app.uses = { LibraryName{ .dependency = "mylib", .target = "mylib" } };
    app.links = app.uses;
    return { std::move(app), std::move(mylib) };
}

}  // namespace

/**
 * The target of a dependency compiles its sources from its root at the
 * standard of its project, writes below deps/<name>/, and searches its own
 * include/ and settings, each taken against its root.
 */
TEST(CompilePlannerTest, CompilesTheTargetOfADependencyFromItsRoot)
{
    const auto commands = planCompileCommands(settingsFor(Gcc13), executableUsingADependency());

    ASSERT_EQ(commands.size(), 2);
    const CompileCommand& mylib = commands[1];
    EXPECT_EQ(mylib.target, "mylib");
    EXPECT_EQ(mylib.directory, ProjectRoot);
    EXPECT_EQ(mylib.file, "../mylib/src/m.cpp");
    EXPECT_EQ(mylib.output, "build/debug/deps/mylib/obj/mylib/src/m.cpp.o");
    EXPECT_EQ(mylib.arguments[1], "-std=c++17");
    EXPECT_EQ(mylib.searchedDirectories, (std::vector<std::filesystem::path>{ "../mylib/include", "../mylib/private", "../mylib/public" }));
    EXPECT_EQ(mylib.arguments.back(), "build/debug/deps/mylib/obj/mylib/src/m.cpp.o");
    EXPECT_EQ(mylib.arguments[mylib.arguments.size() - 3], "../mylib/src/m.cpp");
}

/**
 * What uses the library of a dependency searches its include/ and its public
 * settings, taken against its root, and keeps the standard of its own
 * project.
 */
TEST(CompilePlannerTest, CompilesWhatUsesADependencyWithItsPublicHeaders)
{
    const auto commands = planCompileCommands(settingsFor(Gcc13), executableUsingADependency());

    ASSERT_EQ(commands.size(), 2);
    const CompileCommand& app = commands[0];
    EXPECT_EQ(app.file, "src/main.cpp");
    EXPECT_EQ(app.output, "build/debug/obj/app/src/main.cpp.o");
    EXPECT_EQ(app.arguments[1], "-std=c++23");
    EXPECT_EQ(app.searchedDirectories, (std::vector<std::filesystem::path>{ "include", "../mylib/include", "../mylib/public" }));
}

/**
 * The flags of a fetched dependency make no errors of warnings, neither when
 * it is compiled nor where its public ones reach what uses it.
 */
TEST(CompilePlannerTest, MakesNoErrorsOfWarningsForAFetchedDependency)
{
    std::vector<TargetSources> targets = executableUsingADependency();
    targets[0].target.settings.compileFlags = { "-Werror=shadow" };
    targets[1].dependency->isFetched = true;
    targets[1].target.settings.compileFlags = { "-Werror", "-DOWN" };
    targets[1].target.publicSettings.compileFlags = { "-pedantic-errors", "-DPUBLIC" };
    targets[1].target.publicSettings.cxxCompileFlags = { "-Werror=conversion" };

    const auto commands = planCompileCommands(settingsFor(Gcc13), targets);

    ASSERT_EQ(commands.size(), 2);
    const auto flagsOf = [](const CompileCommand& command) {
        const auto first = std::ranges::find_if(command.arguments, [](const std::string& argument) {
            return argument.starts_with("-D") || argument.starts_with("-Werror");
        });
        return std::vector<std::string>(first, std::ranges::find(command.arguments, "-MD"));
    };
    EXPECT_EQ(flagsOf(commands[0]), (std::vector<std::string>{ "-Werror=shadow", "-DPUBLIC", "-Wconversion" }));
    EXPECT_EQ(flagsOf(commands[1]), (std::vector<std::string>{ "-DOWN", "-DPUBLIC", "-Wconversion" }));
    EXPECT_EQ(commands[0].fetchedDependency, std::nullopt);
    EXPECT_EQ(commands[1].fetchedDependency, "mylib");
}

/**
 * The flags of a dependency at a path of this machine go on as written.
 */
TEST(CompilePlannerTest, KeepsTheErrorFlagsOfAPathDependency)
{
    std::vector<TargetSources> targets = executableUsingADependency();
    targets[1].target.publicSettings.compileFlags = { "-Werror" };

    const auto commands = planCompileCommands(settingsFor(Gcc13), targets);

    ASSERT_EQ(commands.size(), 2);
    EXPECT_TRUE(std::ranges::contains(commands[0].arguments, "-Werror"));
    EXPECT_TRUE(std::ranges::contains(commands[1].arguments, "-Werror"));
}

/**
 * The target of a dependency takes the languages of the build at the
 * standards of its project, and a target of the project at those of the
 * build.
 */
TEST(CompilePlannerTest, TakesTheStandardsOfTheProjectOfATarget)
{
    BuildSettings settings = settingsFor(Gcc13);
    settings.c = CCompileSettings{ .compiler = "/usr/bin/cc", .driver = CompilerDriver{ Gcc13 }, .standard = CStandard::C17, .arguments = { "-isysroot", "/sdk" } };
    const std::vector<TargetSources> targets = executableUsingADependency();

    const TargetLanguages app = languagesOf(settings, targets[0]);
    const TargetLanguages mylib = languagesOf(settings, targets[1]);

    EXPECT_EQ(app.cxx.standard, LanguageStandard::Cxx23);
    ASSERT_TRUE(app.c.has_value());
    EXPECT_EQ(app.c->standard, CStandard::C17);
    EXPECT_EQ(mylib.cxx.standard, LanguageStandard::Cxx17);
    EXPECT_EQ(mylib.cxx.compiler, Compiler);
    ASSERT_TRUE(mylib.c.has_value());
    EXPECT_EQ(mylib.c->standard, CStandard::C11);
    EXPECT_EQ(mylib.c->arguments, (std::vector<std::string>{ "-isysroot", "/sdk" }));
}

/**
 * Without C settings, the target of a dependency has no C language to take
 * its C standard.
 */
TEST(CompilePlannerTest, LeavesTheCLanguageOfATargetAbsentWithoutCSettings)
{
    const TargetLanguages mylib = languagesOf(settingsFor(Gcc13), executableUsingADependency()[1]);

    EXPECT_EQ(mylib.cxx.standard, LanguageStandard::Cxx17);
    EXPECT_FALSE(mylib.c.has_value());
}

/**
 * The library of a dependency is archived below deps/<name>/, and linked
 * from there with its public link flags.
 */
TEST(CompilePlannerTest, ArchivesAndLinksTheLibraryOfADependency)
{
    const auto archives = planArchiveCommands(settingsFor(Gcc13), "/usr/bin/ar", executableUsingADependency());
    const auto links = planLinkCommands(settingsFor(Gcc13), executableUsingADependency());

    ASSERT_EQ(archives.size(), 1);
    EXPECT_EQ(archives[0].output, "build/debug/deps/mylib/lib/libmylib.a");
    EXPECT_EQ(archives[0].inputs, (std::vector<std::filesystem::path>{ "build/debug/deps/mylib/obj/mylib/src/m.cpp.o" }));
    ASSERT_EQ(links.size(), 1);
    EXPECT_EQ(links[0].inputs, (std::vector<std::filesystem::path>{ "build/debug/obj/app/src/main.cpp.o", "build/debug/deps/mylib/lib/libmylib.a" }));
    const std::vector<std::string> tail(links[0].arguments.end() - 3, links[0].arguments.end());
    EXPECT_EQ(tail, (std::vector<std::string>{ "-lm", "-o", "build/debug/bin/app" }));
}

/**
 * A library of a dependency with no sources reaches what uses it with its
 * public settings, and is neither archived nor linked.
 */
TEST(CompilePlannerTest, GivesOnlyThePublicSettingsOfALibraryOfHeadersAlone)
{
    std::vector<TargetSources> targets = executableUsingADependency();
    targets[1].sources.clear();

    EXPECT_TRUE(planArchiveCommands(settingsFor(Gcc13), "/usr/bin/ar", targets).empty());
    const auto compiles = planCompileCommands(settingsFor(Gcc13), targets);
    ASSERT_EQ(compiles.size(), 1);
    EXPECT_EQ(compiles[0].searchedDirectories, (std::vector<std::filesystem::path>{ "include", "../mylib/include", "../mylib/public" }));
    const auto links = planLinkCommands(settingsFor(Gcc13), targets);
    ASSERT_EQ(links.size(), 1);
    EXPECT_EQ(links[0].inputs, (std::vector<std::filesystem::path>{ "build/debug/obj/app/src/main.cpp.o" }));
    const std::vector<std::string> tail(links[0].arguments.end() - 3, links[0].arguments.end());
    EXPECT_EQ(tail, (std::vector<std::string>{ "-lm", "-o", "build/debug/bin/app" }));
}

/**
 * A library that another build system builds is linked as each of its files in
 * their order, and archived by no command.
 */
TEST(CompilePlannerTest, LinksTheFilesOfALibraryAnotherBuildSystemBuilds)
{
    std::vector<TargetSources> targets = executableUsingADependency();
    targets[1].sources.clear();
    targets[1].prebuiltLibraries = { "build/debug/deps/mylib/install/lib/libb.a", "build/debug/deps/mylib/install/lib/liba.a" };

    EXPECT_TRUE(planArchiveCommands(settingsFor(Gcc13), "/usr/bin/ar", targets).empty());
    const auto links = planLinkCommands(settingsFor(Gcc13), targets);
    ASSERT_EQ(links.size(), 1);
    EXPECT_EQ(links[0].inputs, (std::vector<std::filesystem::path>{ "build/debug/obj/app/src/main.cpp.o", "build/debug/deps/mylib/install/lib/libb.a", "build/debug/deps/mylib/install/lib/liba.a" }));
}

/**
 * A library of a dependency is told apart from the library of the project
 * that has the same name: each is linked from where it is written, and only
 * the one named passes on its public settings.
 */
TEST(CompilePlannerTest, TellsTheLibraryOfADependencyFromOneOfTheSameName)
{
    TargetSources own = targetWithSources(TargetKind::Library, "core", "", { "src/core.cpp" });
    own.target.publicSettings.linkFlags = { "-lown" };
    TargetSources theirs = targetWithSources(TargetKind::Library, "core", "", { "src/core.cpp" });
    theirs.target.publicSettings.linkFlags = { "-ltheirs" };
    theirs.dependency = DependencyPlacement{ .name = "core", .root = "../core", .standard = LanguageStandard::Cxx23, .cStandard = CStandard::C17, .takesStandardsOfDeclarer = false, .isFetched = false };
    TargetSources app = executableUsing("app", "src/main.cpp", "core");
    app.links = { LibraryName{ .dependency = "core", .target = "core" } };

    const auto links = planLinkCommands(settingsFor(Gcc13), { app, own, theirs });

    ASSERT_EQ(links.size(), 1);
    EXPECT_EQ(links[0].inputs, (std::vector<std::filesystem::path>{ "build/debug/obj/app/src/main.cpp.o", "build/debug/deps/core/lib/libcore.a" }));
    const std::vector<std::string> tail(links[0].arguments.end() - 3, links[0].arguments.end());
    EXPECT_EQ(tail, (std::vector<std::string>{ "-ltheirs", "-o", "build/debug/bin/app" }));
}
