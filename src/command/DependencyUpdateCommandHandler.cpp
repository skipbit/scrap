#include "command/DependencyUpdateCommandHandler.h"

#include "command/DependencyOptions.h"
#include "command/DependencyResolution.h"
#include "command/DependencyUpdateText.h"
#include "command/Diagnostic.h"
#include "command/ExitCode.h"
#include "command/InvocationContext.h"
#include "command/ParsedOptions.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolchainLock.h"
#include "project/Lockfile.h"
#include "project/ProjectLoader.h"

#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * Fix the newest installed version of the toolchain @p project names in place
 * of that of @p before, what scrap.lock holds.
 *
 * @return The exit code of the command.
 */
int updateToolchain(const RuntimeEnvironment& env, const Project::LoadedProject& project, const Project::Lockfile& before)
{
    const std::optional<std::string>& named = project.manifest.toolchain;
    if (! named.has_value()) {
        std::cerr << renderNoToolchainToUpdate();
        return 1;
    }
    auto newest = newestToolchainToLock(env, *named, before.toolchain);
    if (! newest.has_value()) {
        std::cerr << renderDiagnostic(newest.error());
        return 1;
    }
    Project::Lockfile after = before;
    after.toolchain = std::move(*newest);
    if (const auto written = writeLockfile(project, before, after, DependencyOptions{}); ! written.has_value()) {
        return written.error();
    }
    std::cerr << renderLockfileChanges(before, after);
    return 0;
}

}  // anonymous namespace

int DependencyUpdateCommandHandler::execute(const InvocationContext& ctx)
{
    const std::vector<std::string>& names = ctx.options.positional;
    const bool movesToolchain = isGiven(ctx.options, ToolchainOption);
    if (movesToolchain && ! names.empty()) {
        std::cerr << renderToolchainUpdatedAlone();
        return UsageErrorExitCode;
    }
    const auto project = Project::loadProject(ctx.env->workingDirectory);
    if (! project.has_value()) {
        std::cerr << renderProjectError(project.error());
        return 1;
    }
    const auto before = readLockfile(*project);
    if (! before.has_value()) {
        return before.error();
    }
    if (movesToolchain) {
        return updateToolchain(*ctx.env, *project, *before);
    }
    const Project::Lockfile kept = names.empty() ? Project::withoutCommits(*before) : Project::withoutCommitsOf(*before, names);
    const DependencyOptions options{ .updating = names };
    const auto resolution = resolveDependencies(*ctx.env, *project, kept, options);
    if (! resolution.has_value()) {
        return resolution.error();
    }
    for (const std::string& name : names) {
        if (const auto refusal = renderUpdateRefusal(name, *before, resolution->graph); refusal.has_value()) {
            std::cerr << *refusal;
            return 1;
        }
    }
    if (const auto written = writeLockfile(*project, *before, resolution->lockfile, options); ! written.has_value()) {
        return written.error();
    }
    std::cerr << renderLockfileChanges(*before, resolution->lockfile);
    return 0;
}

}  // namespace scrap::Command
