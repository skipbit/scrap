#pragma once

#include "command/DependencyOptions.h"
#include "command/ProjectDependencies.h"
#include "compile/BuildProfile.h"
#include "compile/CompileCommand.h"
#include "compile/CompilePlanner.h"
#include "project/Manifest.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"

#include <expected>  // IWYU pragma: keep
#include <vector>

namespace scrap::Command {

struct RuntimeEnvironment;

/**
 * @brief The commands that compile a project, and what they were made from.
 */
struct ProjectCompiles {
    Compile::BuildSettings settings;
    bool systemCompilers;  ///< Whether the compilers are those of the system rather than of an installed toolchain.
    std::vector<Project::TargetSources> sources;
    std::vector<Compile::CompileCommand> commands;
    /// What CMake is to build before the commands run, as
    /// buildCmakeDependencies() does.
    std::vector<CmakeDependency> cmakeDependencies;
};

/**
 * @brief The targets of a loaded project, reporting on standard error a
 *        project that declares none, or more than one library.
 *
 * @return The targets, or the exit code of the failure it reported (1).
 */
[[nodiscard]] std::expected<std::vector<Project::Target>, int> resolveProjectTargets(const Project::LoadedProject& project);

/**
 * @brief Writes @p commands to compile_commands.json in the directory of
 *        @p profile, reporting a failure on standard error.
 *
 * @return Nothing, or the exit code of the failure it reported (1).
 */
[[nodiscard]] std::expected<void, int> writeProjectDatabase(const Project::LoadedProject& project,
                                                            Compile::BuildProfile profile,
                                                            const std::vector<Compile::CompileCommand>& commands);

/**
 * @brief The commands that compile every source of @p targets for
 *        @p profile, as scrap build runs them, without compiling.
 *
 * Collects the sources, resolves the dependencies, adds their targets as
 * withDependencies() does, resolves the compilers, named on standard error
 * with where they came from, and brings scrap.lock up to what was resolved,
 * including the toolchain of the compiler. A locked scrap.lock that would
 * change is reported and left as it is. Each failure is reported on standard
 * error with the next step. Nothing is written to the build directory.
 *
 * @param env The environment the command runs in.
 * @param project The project to compile.
 * @param profile What to compile it for.
 * @param targets The targets of the project; at least one.
 * @param dependencyOptions What obtaining the dependencies may not do.
 * @return The commands, or the exit code of the failure it reported (1).
 */
[[nodiscard]] std::expected<ProjectCompiles, int> planProjectCompiles(const RuntimeEnvironment& env,
                                                                      const Project::LoadedProject& project,
                                                                      Compile::BuildProfile profile,
                                                                      const std::vector<Project::Target>& targets,
                                                                      const DependencyOptions& dependencyOptions);

/**
 * @brief Writes the commands of @p compiles to compile_commands.json in the
 *        directory of their profile, then checks that the compilers can build
 *        the standards the project and its dependencies state.
 *
 * An editor reads the commands whether or not they can run. Each failure is
 * reported on standard error with the next step.
 *
 * @return Nothing, or the exit code of the failure it reported (1).
 */
[[nodiscard]] std::expected<void, int> writeProjectCompiles(const Project::LoadedProject& project, const ProjectCompiles& compiles);

}  // namespace scrap::Command
