#include "command/ProjectBuild.h"

#include "build/BuildLock.h"
#include "build/BuildStep.h"
#include "build/BuildSteps.h"
#include "build/Parallelism.h"
#include "build/StepHistory.h"
#include "build/StepRunner.h"
#include "command/ArchiverLookup.h"
#include "command/BuildProgress.h"
#include "command/CmakeDependencies.h"
#include "command/DependencyOptions.h"
#include "command/DependencyWarnings.h"
#include "command/ParsedOptions.h"
#include "command/ProjectCompiles.h"
#include "command/ProjectDiagnostic.h"
#include "command/ProjectEnvironment.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolOutput.h"
#include "command/WarningKeepingRunner.h"
#include "compile/ArchiveCommand.h"
#include "compile/BuildProfile.h"
#include "compile/CompileCommand.h"
#include "compile/CompilePlanner.h"
#include "project/Manifest.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"
#include "project/TargetResolver.h"

#include <algorithm>
#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * The directory of a build kept locked, and whether another command held it
 * first.
 */
struct LockedForBuild {
    Build::BuildDirectoryLock lock;
    bool waited = false;
};

/**
 * Lock the directory builds of @p project for @p profile write to, telling
 * on standard error when another command holds it, and why it cannot be
 * locked.
 */
std::expected<LockedForBuild, int> lockForBuild(const Project::LoadedProject& project, const Compile::BuildProfile profile)
{
    const std::filesystem::path directory{ Compile::buildDirectoryOf(profile) };
    bool waited = false;
    auto lock = Build::lockBuildDirectory(project.root / directory, [&] {
        waited = true;
        std::cerr << renderWaitingForBuild(directory);
    });
    if (! lock.has_value()) {
        std::cerr << renderBuildLockFailure(lock.error());
        return std::unexpected(1);
    }
    return LockedForBuild{ .lock = std::move(*lock), .waited = waited };
}

/**
 * Finish a project that states it builds nothing.
 *
 * Nothing of the system is asked for, since nothing is compiled. The
 * database of @p project is emptied so an editor stops reading the commands
 * of targets the project no longer has.
 */
std::expected<void, int> finishWithNothingToBuild(const Project::LoadedProject& project, const Compile::BuildProfile profile)
{
    const auto written = writeProjectDatabase(project, profile, {});
    if (! written.has_value()) {
        return std::unexpected(written.error());
    }
    std::cerr << renderBuildFinished(profile);
    return {};
}

/**
 * The commands that archive the libraries among @p targets, with the
 * archiver the compiler names. An archiver that cannot be found is reported;
 * without a library to archive, none is looked for.
 */
std::expected<std::vector<Compile::ArchiveCommand>, int> planArchives(const RuntimeEnvironment& env,
                                                                      const Compile::BuildSettings& settings,
                                                                      const std::vector<Project::TargetSources>& targets)
{
    if (std::ranges::none_of(targets, Project::isArchived)) {
        return std::vector<Compile::ArchiveCommand>{};
    }
    const auto archiver = lookUpArchiver(settings.cxx.compiler, env.systemSearchPaths);
    if (! archiver.has_value()) {
        return std::unexpected(archiver.error());
    }
    return Compile::planArchiveCommands(settings, *archiver, targets);
}

/**
 * The names of @p targets, in their order.
 */
std::vector<std::string> namesOf(const std::vector<Project::Target>& targets)
{
    std::vector<std::string> names;
    names.reserve(targets.size());
    for (const Project::Target& target : targets) {
        names.push_back(target.name);
    }
    return names;
}

/**
 * Whether @p name is the name of one of @p targets.
 */
bool namesOneOf(const std::vector<Project::Target>& targets, const std::string& name)
{
    return std::ranges::find(targets, name, &Project::Target::name) != targets.end();
}

/**
 * The targets a build of @p target needs among those of @p project, or every
 * target when it is not given. A name the project has no target of is
 * reported, with the targets there are.
 */
std::expected<std::vector<Project::Target>, int> chooseTargets(const Project::LoadedProject& project,
                                                               const std::vector<Project::Target>& targets,
                                                               const std::optional<std::string>& target)
{
    if (! target.has_value()) {
        return targets;
    }
    auto needed = Project::targetsToBuild(targets, *target);
    if (! needed.has_value()) {
        std::cerr << renderNoTargetNamed(project.root, *target, namesOf(targets));
        return std::unexpected(1);
    }
    return std::move(*needed);
}

/**
 * What a build is to do, as the files of the project are when it is planned.
 */
struct BuildPlan {
    std::vector<Project::Target> chosen;
    std::optional<ProjectCompiles> compiles;  ///< Nothing when the project builds nothing.
};

/**
 * Plan a build of @p project without writing to it, reporting what keeps it
 * from being built.
 */
std::expected<BuildPlan, int> planBuild(const RuntimeEnvironment& env,
                                        const Project::LoadedProject& project,
                                        const Compile::BuildProfile profile,
                                        const std::optional<std::string>& target,
                                        const DependencyOptions& dependencyOptions)
{
    const auto targets = resolveProjectTargets(project);
    if (! targets.has_value()) {
        return std::unexpected(targets.error());
    }
    // The name is checked against the project before the system is asked
    // for anything, as the other mistakes in the project are.
    auto chosen = chooseTargets(project, *targets, target);
    if (! chosen.has_value()) {
        return std::unexpected(chosen.error());
    }
    if (targets->empty()) {
        return BuildPlan{ .chosen = std::move(*chosen), .compiles = std::nullopt };
    }
    auto compiles = planProjectCompiles(env, project, profile, *targets, dependencyOptions);
    if (! compiles.has_value()) {
        return std::unexpected(compiles.error());
    }
    return BuildPlan{ .chosen = std::move(*chosen), .compiles = std::move(*compiles) };
}

/**
 * The sources of the targets of the project among @p chosen, and of every
 * dependency, which the targets of the project use.
 */
std::vector<Project::TargetSources> sourcesOf(const std::vector<Project::TargetSources>& sources, const std::vector<Project::Target>& chosen)
{
    std::vector<Project::TargetSources> kept;
    std::ranges::copy_if(sources, std::back_inserter(kept), [&](const Project::TargetSources& each) {
        return each.dependency.has_value() || namesOneOf(chosen, each.target.name);
    });
    return kept;
}

/**
 * The names of the fetched dependencies @p steps compile sources of.
 */
std::set<std::string> fetchedDependenciesOf(const std::vector<Build::BuildStep>& steps)
{
    std::set<std::string> names;
    for (const Build::BuildStep& step : steps) {
        if (step.fetchedDependency.has_value()) {
            names.insert(*step.fetchedDependency);
        }
    }
    return names;
}

/**
 * Run @p compiles, then archive and link @p targets, @p parallelism steps at
 * once, reporting each step as it runs. A step whose inputs have not changed
 * since it last succeeded is not run.
 */
std::expected<void, int> runBuild(const RuntimeEnvironment& env,
                                  const Compile::BuildSettings& settings,
                                  const std::vector<Compile::CompileCommand>& compiles,
                                  const std::vector<Project::TargetSources>& targets,
                                  const unsigned parallelism)
{
    const auto archives = planArchives(env, settings, targets);
    if (! archives.has_value()) {
        return std::unexpected(archives.error());
    }
    Build::ProgramStepRunner programs;
    WarningKeepingRunner runner{ programs };
    Build::RecordedStepHistory history{ settings.buildDirectory };
    StreamBuildReporter reporter{ std::cerr, standardErrorIsTerminal() };
    const auto steps = Build::buildSteps(compiles, *archives, Compile::planLinkCommands(settings, targets));
    const auto built = Build::runSteps(steps, runner, history, reporter, parallelism);
    for (const std::string& dependency : fetchedDependenciesOf(steps)) {
        const std::filesystem::path directory = settings.projectRoot / Compile::dependencyDirectory(settings.buildDirectory, dependency);
        const BuildWarnings warnings = keptWarnings(steps, dependency);
        // A build that was stopped told of none.
        if (runner.compiledDependencies().contains(dependency) || (! areReported(directory, warnings))) {
            reportWarnings(std::cerr, directory, dependency, warnings);
        }
    }
    if (! built.has_value()) {
        std::cerr << renderStepFailures(built.error());
        return std::unexpected(1);
    }
    std::cerr << renderBuildFinished(settings.profile);
    return {};
}

}  // anonymous namespace

Compile::BuildProfile requestedProfile(const ParsedOptions& options)
{
    return isGiven(options, ReleaseOption) ? Compile::BuildProfile::Release : Compile::BuildProfile::Debug;
}

std::optional<unsigned> requestedJobs(const ParsedOptions& options)
{
    const auto found = options.named.find(std::string{ JobsOption });
    if (found == options.named.end()) {
        return std::nullopt;
    }
    const std::int64_t asked = std::get<std::int64_t>(found->second);
    return static_cast<unsigned>(std::min<std::int64_t>(asked, std::numeric_limits<unsigned>::max()));
}

std::optional<std::string> requestedName(const ParsedOptions& options, const std::string_view option)
{
    const auto found = options.named.find(std::string{ option });
    if (found == options.named.end()) {
        return std::nullopt;
    }
    const std::string* const name = std::get_if<std::string>(&found->second);
    return (name != nullptr) ? std::optional<std::string>{ *name } : std::nullopt;
}

std::expected<BuiltProject, int> buildProject(const RuntimeEnvironment& env,
                                              const Project::LoadedProject& project,
                                              const Compile::BuildProfile profile,
                                              const std::optional<std::string>& target,
                                              const std::optional<unsigned>& jobs,
                                              const DependencyOptions& dependencyOptions)
{
    auto plan = planBuild(env, project, profile, target, dependencyOptions);
    if (! plan.has_value()) {
        return std::unexpected(plan.error());
    }
    // Taken once the project is known to build, so one that does not leaves
    // no build directory behind.
    auto locked = lockForBuild(project, profile);
    if (! locked.has_value()) {
        return std::unexpected(locked.error());
    }
    // The files may have changed during the wait.
    if (locked->waited) {
        plan = planBuild(env, project, profile, target, dependencyOptions);
        if (! plan.has_value()) {
            return std::unexpected(plan.error());
        }
    }
    std::optional<ProjectCompiles>& compiles = plan->compiles;
    if (! compiles.has_value()) {
        const auto finished = finishWithNothingToBuild(project, profile);
        if (! finished.has_value()) {
            return std::unexpected(finished.error());
        }
        return BuiltProject{ .directory = Compile::buildDirectoryOf(profile), .lock = std::move(locked->lock) };
    }
    if (const auto written = writeProjectCompiles(project, *compiles); ! written.has_value()) {
        return std::unexpected(written.error());
    }
    noteBuildEnvironment(env, project, *compiles);
    const unsigned parallelism = jobs.value_or(Build::availableParallelism());
    if (const auto built = buildCmakeDependencies(env, project, *compiles, parallelism, dependencyOptions.offline); ! built.has_value()) {
        return std::unexpected(built.error());
    }

    // The database covers every target, so it does not change with the one
    // asked for; only the targets chosen are compiled and linked.
    const std::vector<Project::TargetSources> kept = sourcesOf(compiles->sources, plan->chosen);
    const auto built = runBuild(env,
                                compiles->settings,
                                Compile::planCompileCommands(compiles->settings, kept),
                                kept,
                                parallelism);
    if (! built.has_value()) {
        return std::unexpected(built.error());
    }
    return BuiltProject{ .directory = compiles->settings.buildDirectory, .lock = std::move(locked->lock) };
}

}  // namespace scrap::Command
