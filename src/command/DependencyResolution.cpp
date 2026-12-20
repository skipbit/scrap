#include "command/DependencyResolution.h"

#include "command/DependencyDiagnostic.h"
#include "command/DependencyFetch.h"
#include "command/DependencyOptions.h"
#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/ProjectLoader.h"

#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <system_error>
#include <utility>

namespace scrap::Command {

std::expected<Project::Lockfile, int> readLockfile(const Project::LoadedProject& project)
{
    auto loaded = Project::loadLockfile(project.root);
    if (! loaded.has_value()) {
        std::cerr << renderLockfileError(loaded.error());
        return std::unexpected(1);
    }
    return std::move(*loaded).value_or(Project::Lockfile{});
}

std::expected<DependencyResolution, int> resolveDependencies(const RuntimeEnvironment& env,
                                                             const Project::LoadedProject& project,
                                                             const Project::Lockfile& fixed,
                                                             const DependencyOptions& options)
{
    auto graph = Project::resolveDependencyGraph(project.root, project.manifest, sourceObtainersFor(env, fixed, options));
    if (! graph.has_value()) {
        std::cerr << renderDependencyGraphError(graph.error());
        return std::unexpected(1);
    }
    Project::Lockfile lockfile = Project::lockfileOf(*graph);
    lockfile.toolchain = fixed.toolchain;
    if (const auto checked = checkLocked(fixed, lockfile, options); ! checked.has_value()) {
        return std::unexpected(checked.error());
    }
    return DependencyResolution{ .graph = std::move(*graph), .lockfile = std::move(lockfile) };
}

std::expected<void, int> checkLocked(const Project::Lockfile& before, const Project::Lockfile& lockfile, const DependencyOptions& options)
{
    if (options.locked && (lockfile != before)) {
        std::cerr << renderLockfileOutdated(before, lockfile);
        return std::unexpected(1);
    }
    return {};
}

std::expected<void, int> writeLockfile(const Project::LoadedProject& project,
                                       const Project::Lockfile& before,
                                       const Project::Lockfile& lockfile,
                                       const DependencyOptions& options)
{
    if (options.locked || (lockfile == before)) {
        return {};
    }
    const auto now = readLockfile(project);
    if (! now.has_value()) {
        return std::unexpected(now.error());
    }
    if (*now == lockfile) {
        return {};
    }
    if (*now != before) {
        std::cerr << renderLockfileChangedMeanwhile();
        return std::unexpected(1);
    }
    if (const std::error_code stored = Project::storeLockfile(project.root, lockfile); stored) {
        std::cerr << renderLockfileWriteFailure(stored);
        return std::unexpected(1);
    }
    return {};
}

}  // namespace scrap::Command
