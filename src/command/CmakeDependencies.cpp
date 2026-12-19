#include "command/CmakeDependencies.h"

#include "cmake/CmakeBuild.h"
#include "cmake/ConfigureCommand.h"
#include "cmake/InstalledLibraries.h"
#include "cmake/ToolchainFile.h"
#include "command/ArchiverLookup.h"
#include "command/CmakeText.h"
#include "command/DependencyWarnings.h"
#include "command/ProjectCompiles.h"
#include "command/ProjectDependencies.h"
#include "command/ProjectEnvironment.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolLookup.h"
#include "command/ToolOutput.h"
#include "compile/BuildProfile.h"
#include "compile/CompilePlanner.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"
#include "tool/ExternalTool.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace scrap::Command {

namespace {

/// The command CMake is run as.
constexpr std::string_view CmakeName = "cmake";

/**
 * What every build by CMake of one build of a project shares.
 */
struct SharedBuild {
    Tool::ExternalTool cmake;
    Cmake::Generator generator;
    Cmake::BuildTools tools;
    unsigned parallelism;
    bool offline;
};

/**
 * The build type CMake knows @p profile by.
 */
std::string_view buildTypeOf(const Compile::BuildProfile profile)
{
    switch (profile) {
    case Compile::BuildProfile::Debug:
        return "Debug";
    case Compile::BuildProfile::Release:
        return "Release";
    }
    std::unreachable();
}

/**
 * What CMake compiles, archives and links with for @p settings, or the exit
 * code of the failure it reported.
 */
std::expected<Cmake::BuildTools, int> toolsFor(const RuntimeEnvironment& env, const Compile::BuildSettings& settings)
{
    auto archiver = lookUpArchiver(settings.cxx.compiler, env.systemSearchPaths);
    if (! archiver.has_value()) {
        return std::unexpected(archiver.error());
    }
    return Cmake::BuildTools{ .cCompiler = settings.c.has_value() ? settings.c->compiler : std::filesystem::path{},
                              .cxxCompiler = settings.cxx.compiler,
                              .archiver = std::move(*archiver),
                              .cArguments = settings.c.has_value() ? settings.c->arguments : std::vector<std::string>{},
                              .cxxArguments = settings.cxx.arguments,
                              .linkArguments = settings.linkArguments,
                              .runtimeLibraryDirectories = settings.runtimeLibraryDirectories };
}

/**
 * What the builds of @p compiles share, reporting what is missing for the
 * first of them, or the exit code of that failure.
 */
std::expected<SharedBuild, int> prepare(const RuntimeEnvironment& env, const ProjectCompiles& compiles, const unsigned parallelism, const bool offline)
{
    const std::string& first = compiles.cmakeDependencies.front().name;
    if (! Tool::findTool(CmakeName, env.systemSearchPaths).has_value()) {
        std::cerr << renderNoCmake(first);
        return std::unexpected(1);
    }
    auto generator = Cmake::findGenerator(env.systemSearchPaths);
    if (! generator.has_value()) {
        std::cerr << renderNoBuildProgram(first);
        return std::unexpected(1);
    }
    auto cmake = lookUpTool(CmakeName, env.systemSearchPaths);
    if (! cmake.has_value()) {
        return std::unexpected(cmake.error());
    }
    auto tools = toolsFor(env, compiles.settings);
    if (! tools.has_value()) {
        return std::unexpected(tools.error());
    }
    return SharedBuild{ .cmake = std::move(*cmake), .generator = std::move(*generator), .tools = std::move(*tools), .parallelism = parallelism, .offline = offline };
}

/**
 * Tell what compilers warned of in @p output, which CMake wrote while it
 * built @p dependency in @p directory: apart for a fetched one, and in full
 * for a directory of this machine.
 */
void tellWarnings(const CmakeDependency& dependency, const std::filesystem::path& directory, const std::string& output)
{
    if (dependency.fetchedRoot.has_value()) {
        BuildWarnings warnings;
        std::ignore = takeWarnings(warnings, output);
        reportWarnings(std::cerr, directory, dependency.name, warnings);
    } else if (holdsWarnings(output)) {
        writeToolOutput(std::cerr, output, standardErrorIsTerminal());
    }
}

/**
 * Build @p dependency with CMake for @p settings, and return the libraries
 * it is linked as, or the exit code of the failure it reported.
 */
std::expected<std::vector<std::filesystem::path>, int> buildDependency(const SharedBuild& shared, const Compile::BuildSettings& settings, const CmakeDependency& dependency)
{
    const Cmake::BuildRequest request{ .cmake = shared.cmake,
                                       .generator = shared.generator,
                                       .tools = shared.tools,
                                       .source = { .root = dependency.root, .copied = dependency.fetchedRoot },
                                       .directory = settings.projectRoot / dependency.directory,
                                       .buildType = std::string{ buildTypeOf(settings.profile) },
                                       .arguments = dependency.build.arguments,
                                       .parallelism = shared.parallelism,
                                       .offline = shared.offline,
                                       .ignoresWarningErrors = dependency.fetchedRoot.has_value() };
    if (! Cmake::isInstalled(request)) {
        std::cerr << renderCmakeBuilding(dependency.name);
        const auto built = Cmake::buildAndInstall(request);
        if (! built.has_value()) {
            std::cerr << renderCmakeFailure(dependency.name, shared.cmake, built.error(), shared.offline);
            return std::unexpected(1);
        }
        if (const std::optional<std::string>& written = *built; written.has_value()) {
            tellWarnings(dependency, request.directory, *written);
        }
    }
    auto libraries = Cmake::findLibraries(request.directory, dependency.build.libraries);
    if (! libraries.has_value()) {
        std::cerr << renderLibraryNotInstalled(dependency.name, libraries.error());
        return std::unexpected(1);
    }
    for (std::filesystem::path& library : *libraries) {
        library = library.lexically_relative(settings.projectRoot);
    }
    return std::move(*libraries);
}

}  // anonymous namespace

std::expected<void, int> buildCmakeDependencies(const RuntimeEnvironment& env,
                                                const Project::LoadedProject& project,
                                                ProjectCompiles& compiles,
                                                const unsigned parallelism,
                                                const bool offline)
{
    if (compiles.cmakeDependencies.empty()) {
        return {};
    }
    const auto shared = prepare(env, compiles, parallelism, offline);
    if (! shared.has_value()) {
        return std::unexpected(shared.error());
    }
    noteCmake(project, compiles.settings.profile, shared->cmake);
    for (const CmakeDependency& dependency : compiles.cmakeDependencies) {
        auto libraries = buildDependency(*shared, compiles.settings, dependency);
        if (! libraries.has_value()) {
            return std::unexpected(libraries.error());
        }
        const auto target = std::ranges::find_if(compiles.sources, [&dependency](const Project::TargetSources& entry) {
            return entry.dependency.has_value() && (entry.dependency->name == dependency.name);
        });
        target->prebuiltLibraries = std::move(*libraries);
    }
    return {};
}

}  // namespace scrap::Command
