#include "command/ProjectCompiles.h"

#include "command/CompilerChoice.h"
#include "command/DependencyDiagnostic.h"
#include "command/DependencyOptions.h"
#include "command/DependencyResolution.h"
#include "command/Diagnostic.h"
#include "command/FixedToolchainInstall.h"
#include "command/ProjectDependencies.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolchainLock.h"
#include "command/ToolchainNaming.h"
#include "compile/BuildProfile.h"
#include "compile/CompilationDatabase.h"
#include "compile/CompileCommand.h"
#include "compile/CompilePlanner.h"
#include "compile/CompilerDriver.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"
#include "project/TargetResolver.h"
#include "toolchain/CompilerIdentity.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/MacSdk.h"
#include "toolchain/ToolchainArguments.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * The library among @p sources that has none, or nothing when every library
 * has sources.
 */
const Project::TargetSources* libraryWithoutSources(const std::vector<Project::TargetSources>& sources)
{
    const auto found = std::ranges::find_if(sources, [](const Project::TargetSources& each) {
        return (each.target.kind == Project::TargetKind::Library) && each.sources.empty();
    });
    return (found != sources.end()) ? &*found : nullptr;
}

/**
 * The sources of each of @p targets. What below src/ is left out is named.
 * Sources that cannot be decided, or a library left with nothing to build it
 * from, are reported.
 */
std::expected<std::vector<Project::TargetSources>, int> sourcesToBuild(const Project::LoadedProject& project,
                                                                       const std::vector<Project::Target>& targets)
{
    auto collected = Project::collectSources(project.root, targets);
    if (! collected.has_value()) {
        std::cerr << renderSourceCollectionError(collected.error());
        return std::unexpected(1);
    }
    for (const Project::LeftOutEntry& entry : collected->leftOut) {
        std::cerr << renderLeftOut(entry);
    }
    if (const Project::TargetSources* const found = libraryWithoutSources(collected->targets); found != nullptr) {
        std::cerr << renderLibraryWithoutSources(found->target.name);
        return std::unexpected(1);
    }
    return std::move(collected->targets);
}

/**
 * Whether @p build has a C source. A project CMake builds may have some, as
 * CMake asks for a C compiler unless it is told otherwise.
 */
CSources cSourcesAmong(const BuildTargets& build)
{
    const bool present = ! build.cmakeDependencies.empty() || std::ranges::any_of(build.sources, [](const Project::TargetSources& entry) {
        return std::ranges::any_of(entry.sources, [](const std::filesystem::path& source) {
            return Project::languageOf(source) == Project::SourceLanguage::C;
        });
    });
    return present ? CSources::Present : CSources::Absent;
}

/**
 * The compiler the build of @p project uses, and its C compiler for a build
 * with @p cSources, given what scrap.lock holds (@p fixed). The toolchain it
 * fixes is installed first when the build uses it and it is not installed,
 * as @p options allow. When none can be used, the reason is reported.
 */
std::expected<ChosenCompiler, int> installAndFindCompiler(const RuntimeEnvironment& env,
                                                          const Project::LoadedProject& project,
                                                          const CSources cSources,
                                                          const Project::Lockfile& fixed,
                                                          const DependencyOptions& options)
{
    if (const auto installed = installFixedToolchain(env, ToolchainVariable::Followed, project.manifest.toolchain, fixed, options); ! installed.has_value()) {
        return std::unexpected(installed.error());
    }
    auto chosen = chooseCompiler(env, ProjectToolchain{ .named = project.manifest.toolchain, .fixed = fixed.toolchain }, cSources);
    if (! chosen.has_value()) {
        std::cerr << chosen.error();
        return std::unexpected(1);
    }
    return std::move(*chosen);
}

/**
 * What @p compiler is given to compile and link against the macOS SDK.
 * Reports an SDK that cannot be found.
 */
std::expected<std::vector<std::string>, int> sdkArgumentsFor(const RuntimeEnvironment& env, const ChosenCompiler& compiler)
{
    const std::optional<Toolchain::HostEnvironment> host = Toolchain::hostEnvironment();
    const std::string_view platform = host.has_value() ? host->platform : std::string_view{};
    auto arguments = Toolchain::sdkArguments(! compiler.toolchain.has_value(), platform, env.sdkRoot, Toolchain::askXcrunForSdkPath);
    if (! arguments.has_value()) {
        std::cerr << renderSdkNotFound(compiler.compiler);
        return std::unexpected(1);
    }
    return std::move(*arguments);
}

/**
 * @p arguments with @p sdk added.
 */
std::vector<std::string> withSdk(std::vector<std::string> arguments, const std::vector<std::string>& sdk)
{
    arguments.insert(arguments.end(), sdk.begin(), sdk.end());
    return arguments;
}

/**
 * What compiles the C sources of @p project with @p compiler: the C standard
 * it states, and the macOS SDK. The toolchain's compile arguments choose a
 * C++ library and are not given.
 */
Compile::CCompileSettings cSettingsFor(const Project::LoadedProject& project, const std::filesystem::path& compiler, const std::vector<std::string>& sdk)
{
    return Compile::CCompileSettings{ .compiler = compiler,
                                      .driver = Compile::CompilerDriver{ Toolchain::identifyCCompiler(compiler) },
                                      .standard = project.manifest.package.cStandard,
                                      .arguments = sdk };
}

/**
 * The settings to build @p project with @p compiler: what the compilers are
 * given. The macOS SDK is asked for before the compilers are identified.
 */
std::expected<Compile::BuildSettings, int> settingsFor(const RuntimeEnvironment& env,
                                                       const Project::LoadedProject& project,
                                                       const Compile::BuildProfile profile,
                                                       const std::filesystem::path& buildDirectory,
                                                       const ChosenCompiler& compiler)
{
    const auto sdk = sdkArgumentsFor(env, compiler);
    if (! sdk.has_value()) {
        return std::unexpected(sdk.error());
    }
    auto cSettings = compiler.cCompiler.transform([&project, &sdk](const std::filesystem::path& cCompiler) {
        return cSettingsFor(project, cCompiler, *sdk);
    });
    return Compile::BuildSettings{
        .projectRoot = project.root,
        .buildDirectory = buildDirectory,
        .cxx = Compile::CxxCompileSettings{ .compiler = compiler.compiler,
                                            .driver = Compile::CompilerDriver{ Toolchain::identifyCompiler(compiler.compiler) },
                                            .standard = project.manifest.package.standard,
                                            .arguments = withSdk(compiler.arguments.compile, *sdk) },
        .profile = profile,
        .runtimeLibraryDirectories = compiler.runtimeLibraryDirectories,
        .linkArguments = withSdk(compiler.arguments.link, *sdk),
        .c = std::move(cSettings)
    };
}

/**
 * Whether the compiler of @p language can build the standard it states. One
 * that cannot is reported.
 */
template <typename Standard>
bool supportsTheStandard(const Compile::LanguageSettings<Standard>& language)
{
    if (language.driver.standardOption(language.standard).has_value()) {
        return true;
    }
    std::cerr << renderUnsupportedStandard(language.compiler, language.standard);
    return false;
}

/**
 * Whether the compilers of @p settings can build the standards it states.
 * Each one that cannot is reported, the C++ one first, so both are known at
 * once.
 */
bool supportsTheStandards(const Compile::BuildSettings& settings)
{
    const bool cxxSupported = supportsTheStandard(settings.cxx);
    const bool cSupported = ! settings.c.has_value() || supportsTheStandard(*settings.c);
    return cxxSupported && cSupported;
}

/**
 * Whether the compiler of @p language can build the standard the project of
 * @p dependency states. One that cannot is reported with the dependency.
 */
template <typename Standard>
bool supportsTheStandardOf(const Compile::LanguageSettings<Standard>& language, const Project::DependencyPlacement& dependency)
{
    if (language.driver.standardOption(language.standard).has_value()) {
        return true;
    }
    std::cerr << renderUnsupportedStandard(language.compiler, language.standard, dependency);
    return false;
}

/**
 * Whether the compilers of @p settings can build the standards the project
 * of each dependency among @p sources states. Each one that cannot is
 * reported, so all are known at once. A dependency built at the standards
 * of the project that declares it is left to the check of that project.
 */
bool supportsTheStandardsOfDependencies(const Compile::BuildSettings& settings, const std::vector<Project::TargetSources>& sources)
{
    bool supported = true;
    for (const Project::TargetSources& entry : sources) {
        if (! entry.dependency.has_value() || entry.dependency->takesStandardsOfDeclarer) {
            continue;
        }
        const Compile::TargetLanguages languages = Compile::languagesOf(settings, entry);
        const bool cxxSupported = supportsTheStandardOf(languages.cxx, *entry.dependency);
        const bool cSupported = ! languages.c.has_value() || supportsTheStandardOf(*languages.c, *entry.dependency);
        supported = supported && cxxSupported && cSupported;
    }
    return supported;
}

}  // anonymous namespace

std::expected<std::vector<Project::Target>, int> resolveProjectTargets(const Project::LoadedProject& project)
{
    auto targets = Project::resolveTargets(project.root, project.manifest);
    if (! targets.has_value()) {
        std::cerr << renderNoTargetToBuild(project.root);
        return std::unexpected(1);
    }
    if (std::ranges::count(*targets, Project::TargetKind::Library, &Project::Target::kind) > 1) {
        std::cerr << renderSeveralLibraries();
        return std::unexpected(1);
    }
    return std::move(*targets);
}

std::expected<void, int> writeProjectDatabase(const Project::LoadedProject& project,
                                              const Compile::BuildProfile profile,
                                              const std::vector<Compile::CompileCommand>& commands)
{
    const auto written = Compile::writeCompilationDatabase(project.root / Compile::buildDirectoryOf(profile), commands);
    if (! written.has_value()) {
        std::cerr << renderCompilationDatabaseFailure(written.error());
        return std::unexpected(1);
    }
    return {};
}

std::expected<ProjectCompiles, int> planProjectCompiles(const RuntimeEnvironment& env,
                                                        const Project::LoadedProject& project,
                                                        const Compile::BuildProfile profile,
                                                        const std::vector<Project::Target>& targets,
                                                        const DependencyOptions& dependencyOptions)
{
    auto projectSources = sourcesToBuild(project, targets);
    if (! projectSources.has_value()) {
        return std::unexpected(projectSources.error());
    }
    const std::filesystem::path buildDirectory{ Compile::buildDirectoryOf(profile) };
    const auto fixed = readLockfile(project);
    if (! fixed.has_value()) {
        return std::unexpected(fixed.error());
    }
    const auto resolution = resolveDependencies(env, project, *fixed, dependencyOptions);
    if (! resolution.has_value()) {
        return std::unexpected(resolution.error());
    }
    auto build = withDependencies(project, std::move(*projectSources), buildDirectory, resolution->graph);
    if (! build.has_value()) {
        return std::unexpected(build.error());
    }
    const auto compiler = installAndFindCompiler(env, project, cSourcesAmong(*build), *fixed, dependencyOptions);
    if (! compiler.has_value()) {
        return std::unexpected(compiler.error());
    }
    auto toolchain = toolchainToLock(env, fixed->toolchain, *compiler);
    if (! toolchain.has_value()) {
        std::cerr << renderDiagnostic(toolchain.error());
        return std::unexpected(1);
    }
    std::cerr << compiler->announcement;
    const Project::Lockfile lockfile = Project::lockfileOf(resolution->graph, std::move(*toolchain));
    if (const auto checked = checkLocked(*fixed, lockfile, dependencyOptions); ! checked.has_value()) {
        return std::unexpected(checked.error());
    }
    if (const auto written = writeLockfile(project, *fixed, lockfile, dependencyOptions); ! written.has_value()) {
        return std::unexpected(written.error());
    }
    auto settings = settingsFor(env, project, profile, buildDirectory, *compiler);
    if (! settings.has_value()) {
        return std::unexpected(settings.error());
    }
    auto commands = Compile::planCompileCommands(*settings, build->sources);
    return ProjectCompiles{ .settings = std::move(*settings),
                            .systemCompilers = ! compiler->toolchain.has_value(),
                            .sources = std::move(build->sources),
                            .commands = std::move(commands),
                            .cmakeDependencies = std::move(build->cmakeDependencies) };
}

std::expected<void, int> writeProjectCompiles(const Project::LoadedProject& project, const ProjectCompiles& compiles)
{
    if (const auto written = writeProjectDatabase(project, compiles.settings.profile, compiles.commands); ! written.has_value()) {
        return std::unexpected(written.error());
    }
    const bool projectSupported = supportsTheStandards(compiles.settings);
    if (! supportsTheStandardsOfDependencies(compiles.settings, compiles.sources) || ! projectSupported) {
        return std::unexpected(1);
    }
    return {};
}

}  // namespace scrap::Command
