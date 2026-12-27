#include "command/DependencyFetchCommandHandler.h"

#include "command/DependencyOptions.h"
#include "command/DependencyResolution.h"
#include "command/FixedToolchainInstall.h"
#include "command/InvocationContext.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "project/Lockfile.h"
#include "project/ProjectLoader.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <optional>
#include <string>
#include <variant>

namespace scrap::Command {

namespace {

/**
 * The line that tells how many dependencies of @p lockfile are fetched ones,
 * now kept on this machine. It is empty when there are none and the command
 * has reported installing a toolchain (@p toolchainInstalled).
 */
std::string renderFetched(const Project::Lockfile& lockfile, const bool toolchainInstalled)
{
    const auto count = std::ranges::count_if(lockfile.dependencies, [](const Project::LockedDependency& dependency) {
        return ! std::holds_alternative<Project::LockedPath>(dependency.source);
    });
    if (count == 0) {
        return toolchainInstalled ? "" : "Nothing to fetch: the project has no dependency from git or a URL\n";
    }
    return std::to_string(count) + (count == 1 ? " dependency is" : " dependencies are") + " fetched and kept on this machine\n";
}

}  // anonymous namespace

int DependencyFetchCommandHandler::execute(const InvocationContext& ctx)
{
    const auto project = Project::loadProject(ctx.env->workingDirectory);
    if (! project.has_value()) {
        std::cerr << renderProjectError(project.error());
        return 1;
    }
    const DependencyOptions options = requestedDependencyOptions(ctx.options);
    const auto fixed = readLockfile(*project);
    if (! fixed.has_value()) {
        return fixed.error();
    }
    const auto resolution = resolveDependencies(*ctx.env, *project, *fixed, options);
    if (! resolution.has_value()) {
        return resolution.error();
    }
    const auto installed = installFixedToolchain(*ctx.env, ToolchainVariable::PassedOver, project->manifest.toolchain, *fixed, options);
    if (! installed.has_value()) {
        return installed.error();
    }
    Project::Lockfile lockfile = resolution->lockfile;
    if (const std::optional<Project::LockedToolchain>& added = *installed; added.has_value()) {
        lockfile.toolchain = *added;
    }
    if (const auto written = writeLockfile(*project, *fixed, lockfile, options); ! written.has_value()) {
        return written.error();
    }
    std::cerr << renderFetched(resolution->lockfile, installed->has_value());
    return 0;
}

}  // namespace scrap::Command
