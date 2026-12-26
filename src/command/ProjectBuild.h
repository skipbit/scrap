#pragma once

#include "build/BuildLock.h"
#include "command/DependencyOptions.h"
#include "compile/BuildProfile.h"
#include "project/ProjectLoader.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace scrap::Command {

struct ParsedOptions;
struct RuntimeEnvironment;

/// The option that asks a build, or the build before a run, for the release profile.
inline constexpr std::string_view ReleaseOption = "release";

/// The option that sets how many steps of a build run at once.
inline constexpr std::string_view JobsOption = "jobs";

/// The option that names the one target scrap build builds.
inline constexpr std::string_view TargetOption = "target";

/**
 * @brief The profile the options of a command ask for: release when
 *        ReleaseOption is given, debug otherwise.
 */
[[nodiscard]] Compile::BuildProfile requestedProfile(const ParsedOptions& options);

/**
 * @brief The number of steps of a build to run at once that JobsOption gives,
 *        or nothing when it is not given.
 *
 * JobsOption is declared as a PositiveInt64, so its value is 1 or more. A
 * value larger than unsigned holds is taken as the largest unsigned.
 */
[[nodiscard]] std::optional<unsigned> requestedJobs(const ParsedOptions& options);

/**
 * @brief The name the options of a command give to @p option, or nothing
 *        when it is not given.
 */
[[nodiscard]] std::optional<std::string> requestedName(const ParsedOptions& options, std::string_view option);

/**
 * @brief Where a project was built, kept from other commands while this lives.
 */
struct BuiltProject {
    std::filesystem::path directory;  ///< Relative to the project root.
    Build::BuildDirectoryLock lock;
};

/**
 * @brief Build a loaded project, reporting each step and any failure on
 *        standard error.
 *
 * Decides what the project builds, writes the command for each source of
 * every target to compile_commands.json in the directory of @p profile, then
 * compiles and links the targets @p target needs, or every target when it is
 * not given. Before it writes to the directory of @p profile it waits for
 * another command that uses it, and then plans the build again, as the
 * sources may have changed. Others wait until the result is destroyed.
 * When nothing was found to build, no target has the name asked for, its
 * sources cannot be read, no compiler can be used, or a step fails, reports
 * the cause and the next step.
 *
 * @param env The environment the command runs in.
 * @param project The project to build.
 * @param profile What to build it for.
 * @param target The one target to build, when one is asked for.
 * @param jobs How many steps run at once; as many as the system has
 *   processors for when not given.
 * @param dependencyOptions What obtaining the dependencies may not do.
 * @return Where it built, or the exit code of the failure it reported (1).
 */
[[nodiscard]] std::expected<BuiltProject, int> buildProject(const RuntimeEnvironment& env,
                                                            const Project::LoadedProject& project,
                                                            Compile::BuildProfile profile,
                                                            const std::optional<std::string>& target,
                                                            const std::optional<unsigned>& jobs,
                                                            const DependencyOptions& dependencyOptions);

}  // namespace scrap::Command
