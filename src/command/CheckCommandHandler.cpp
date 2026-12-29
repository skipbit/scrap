#include "command/CheckCommandHandler.h"

#include "build/Parallelism.h"
#include "check/ClangTidy.h"
#include "check/ParallelAnalysis.h"
#include "command/CheckText.h"
#include "command/CmakeDependencies.h"
#include "command/DependencyOptions.h"
#include "command/InvocationContext.h"
#include "command/ProjectBuild.h"
#include "command/ProjectCompiles.h"
#include "command/ProjectEnvironment.h"
#include "command/ProjectPaths.h"
#include "command/ProjectPathsText.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolLookup.h"
#include "command/ToolOutput.h"
#include "compile/BuildProfile.h"
#include "project/FileSelection.h"
#include "project/Manifest.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"
#include "tool/ExternalTool.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/MacSdk.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

/// The command as the messages name it.
constexpr std::string_view CommandName = "check";

/**
 * Check @p project, which states it builds nothing, for @p profile: its
 * compile_commands.json is emptied, as a build empties it, without asking the
 * system for a compiler, and each of the @p requested files is left out with
 * a warning. Returns the exit code.
 */
int checkNothing(const Project::LoadedProject& project, const Compile::BuildProfile profile, const std::vector<Project::RequestedPath>& requested)
{
    if (const auto written = writeProjectDatabase(project, profile, {}); ! written.has_value()) {
        return written.error();
    }
    static_cast<void>(selectRequestedFiles({}, requested, CommandName));
    return 0;
}

/**
 * The sources of the project itself among those @p compiles compiles. Those of
 * dependencies are not checked.
 */
std::vector<std::filesystem::path> sourcesToCheck(const ProjectCompiles& compiles)
{
    std::vector<std::filesystem::path> sources;
    for (const Project::TargetSources& target : compiles.sources) {
        if (! target.dependency.has_value()) {
            sources.insert(sources.end(), target.sources.begin(), target.sources.end());
        }
    }
    return sources;
}

/**
 * Whether @p tool enabled no check for one of the files whose analysis
 * failed. Only those are asked, so a check that passes runs nothing more.
 */
bool anyEnablesNoChecks(const Tool::ExternalTool& tool,
                        const std::filesystem::path& projectRoot,
                        const std::filesystem::path& database,
                        const std::vector<Check::FailedAnalysis>& failures)
{
    return std::ranges::any_of(failures, [&](const Check::FailedAnalysis& failure) {
        return std::holds_alternative<Tool::ToolFailed>(failure.failure) && Check::enablesNoChecks(tool, projectRoot, database, failure.file);
    });
}

/**
 * The variables clang-tidy needs to find the standard library with the
 * commands of @p compiles. Those of an installed toolchain name the SDK.
 */
std::vector<std::string> variablesFor(const RuntimeEnvironment& env, const ProjectCompiles& compiles)
{
    const std::optional<Toolchain::HostEnvironment> host = Toolchain::hostEnvironment();
    const std::string_view platform = host.has_value() ? host->platform : std::string_view{};
    return Toolchain::sdkVariables(compiles.systemCompilers, platform, env.sdkRoot, Toolchain::askXcrunForSdkPath);
}

/**
 * Analyze @p files of @p project with @p tool, given @p variables, and the
 * commands for @p profile, @p parallelism at once, and return the exit code.
 */
int checkFiles(const Tool::ExternalTool& tool,
               const std::vector<std::string>& variables,
               const Project::LoadedProject& project,
               const Compile::BuildProfile profile,
               const std::vector<std::filesystem::path>& files,
               const unsigned parallelism)
{
    const std::filesystem::path database{ Compile::buildDirectoryOf(profile) };
    const Check::FileAnalyzer analyze = [&](const std::filesystem::path& file) {
        return Check::analyzeFile(tool, project.root, database, file, project.manifest.enabledChecks, variables);
    };
    StreamAnalysisReporter reporter{ std::cerr, standardErrorIsTerminal() };
    const auto failures = Check::analyzeFiles(files, analyze, reporter, parallelism);
    if (! failures.empty()) {
        const bool noChecksEnabled = (! project.manifest.enabledChecks.has_value()) && anyEnablesNoChecks(tool, project.root, database, failures);
        std::cerr << renderAnalysisFailures(tool, failures, noChecksEnabled);
        return 1;
    }
    std::cerr << renderCheckFinished(profile);
    return 0;
}

}  // anonymous namespace

int CheckCommandHandler::execute(const InvocationContext& ctx)
{
    const auto loaded = loadProjectWithPaths(ctx.env->workingDirectory, ctx.options.positional);
    if (! loaded.has_value()) {
        std::cerr << renderProjectPathsError(loaded.error(), CommandName);
        return 1;
    }
    const Project::LoadedProject& project = loaded->project;
    const Compile::BuildProfile profile = requestedProfile(ctx.options);

    const auto targets = resolveProjectTargets(project);
    if (! targets.has_value()) {
        return targets.error();
    }
    if (targets->empty()) {
        return checkNothing(project, profile, loaded->requested);
    }
    const DependencyOptions dependencyOptions = requestedDependencyOptions(ctx.options);
    auto compiles = planProjectCompiles(*ctx.env, project, profile, *targets, dependencyOptions);
    if (! compiles.has_value()) {
        return compiles.error();
    }
    if (const auto written = writeProjectCompiles(project, *compiles); ! written.has_value()) {
        return written.error();
    }
    const std::vector<std::filesystem::path> files = selectRequestedFiles(sourcesToCheck(*compiles), loaded->requested, CommandName);
    if (files.empty()) {
        return 0;
    }

    const auto tool = lookUpTool(Check::ClangTidyName, ctx.env->systemSearchPaths);
    if (! tool.has_value()) {
        return tool.error();
    }
    noteCheckTool(project, *tool);
    const unsigned parallelism = requestedJobs(ctx.options).value_or(Build::availableParallelism());
    // The headers of a dependency CMake builds are there once it is installed.
    if (const auto built = buildCmakeDependencies(*ctx.env, project, *compiles, parallelism, dependencyOptions.offline); ! built.has_value()) {
        return built.error();
    }
    return checkFiles(*tool, variablesFor(*ctx.env, *compiles), project, profile, files, parallelism);
}

}  // namespace scrap::Command
