#include "command/DependencyUpdateCommandHandler.h"

#include "command/DependencyOptions.h"
#include "command/DependencyResolution.h"
#include "command/DependencyUpdateText.h"
#include "command/InvocationContext.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "project/Lockfile.h"
#include "project/ProjectLoader.h"

#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <string>
#include <vector>

namespace scrap::Command {

int DependencyUpdateCommandHandler::execute(const InvocationContext& ctx)
{
    const auto project = Project::loadProject(ctx.env->workingDirectory);
    if (! project.has_value()) {
        std::cerr << renderProjectError(project.error());
        return 1;
    }
    const auto before = readLockfile(*project);
    if (! before.has_value()) {
        return before.error();
    }
    const std::vector<std::string>& names = ctx.options.positional;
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
