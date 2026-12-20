#pragma once

#include "command/DependencyOptions.h"
#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace scrap::Command {

/**
 * @brief A dependency that CMake builds.
 */
struct CmakeDependency {
    std::string name;
    std::filesystem::path root;                        ///< Where its CMakeLists.txt is, absolute.
    std::optional<std::filesystem::path> fetchedRoot;  ///< The root of the fetched dependency it is or lies in, absolute.
    Project::CmakeBuild build;
    std::filesystem::path directory;  ///< Where it is built and installed, relative to the project root.
};

/**
 * @brief What a build is made of: its targets, and what CMake builds first.
 */
struct BuildTargets {
    std::vector<Project::TargetSources> sources;
    std::vector<CmakeDependency> cmakeDependencies;
    Project::Lockfile lockfile;  ///< What scrap.lock is to hold for the dependencies, with the toolchain it held.
};

/**
 * @brief The targets of a project with those its dependencies add, reporting
 *        on standard error what keeps the dependencies from being built.
 *
 * Resolves the graph of dependencies, fetching those fetched into the store
 * below the scrap home at the hashes scrap.lock fixes. Each target of the project then uses
 * the libraries whose public settings reach it, and each executable links
 * every library of the graph. The library of each dependency follows the
 * targets of the project, built from its own sources at its own place. That
 * of one CMake builds has no sources, and is placed where CMake installs it.
 * scrap.lock is left as it is, and one that is locked and does not hold where
 * each dependency is is reported.
 *
 * @param env The environment of the command.
 * @param project The project being built.
 * @param targets The targets of the project with their sources.
 * @param buildDirectory The build directory, relative to the project root.
 * @param fixed What scrap.lock holds.
 * @param options What obtaining the dependencies may not do.
 * @return What the build is made of, or the exit code of the failure it
 *         reported (1).
 */
[[nodiscard]] std::expected<BuildTargets, int> withDependencies(const RuntimeEnvironment& env,
                                                                const Project::LoadedProject& project,
                                                                std::vector<Project::TargetSources> targets,
                                                                const std::filesystem::path& buildDirectory,
                                                                const Project::Lockfile& fixed,
                                                                const DependencyOptions& options);

}  // namespace scrap::Command
