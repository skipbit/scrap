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
#include <cstddef>
#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <optional>
#include <string>
#include <variant>

namespace scrap::Command {

namespace {

/**
 * How many dependencies of @p lockfile come from git or a URL.
 */
std::ptrdiff_t countFetched(const Project::Lockfile& lockfile)
{
    return std::ranges::count_if(lockfile.dependencies, [](const Project::LockedDependency& dependency) {
        return ! std::holds_alternative<Project::LockedPath>(dependency.source);
    });
}

/**
 * The line that tells @p count fetched dependencies are kept on this machine.
 */
std::string renderFetched(const std::ptrdiff_t count)
{
    if (count == 0) {
        return "Nothing to fetch: the project has no dependency from git or a URL\n";
    }
    return std::to_string(count) + (count == 1 ? " dependency is" : " dependencies are") + " fetched and kept on this machine\n";
}

/**
 * What fetch says once it has @p fetched dependencies and @p toolchain. With no
 * dependency to tell of, a toolchain installed just now has been reported
 * already.
 */
std::string renderOutcome(const std::ptrdiff_t fetched, const std::optional<InstalledFixedToolchain>& toolchain)
{
    if ((fetched == 0) && toolchain.has_value() && (toolchain->arrival == ToolchainArrival::Now)) {
        return {};
    }
    return renderFetched(fetched);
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
    const auto toolchain = installFixedToolchain(*ctx.env, ToolchainVariable::PassedOver, project->manifest.toolchain, *fixed, options);
    if (! toolchain.has_value()) {
        return toolchain.error();
    }
    Project::Lockfile lockfile = resolution->lockfile;
    if (const std::optional<InstalledFixedToolchain>& installed = *toolchain; installed.has_value()) {
        lockfile.toolchain = installed->toolchain;
    }
    if (const auto checked = checkLocked(*fixed, lockfile, options); ! checked.has_value()) {
        return checked.error();
    }
    if (const auto written = writeLockfile(*project, *fixed, lockfile, options); ! written.has_value()) {
        return written.error();
    }
    std::cerr << renderOutcome(countFetched(resolution->lockfile), *toolchain);
    return 0;
}

}  // namespace scrap::Command
