#pragma once

#include "project/DependencyGraph.h"
#include "project/LanguageStandard.h"
#include "project/Lockfile.h"
#include "project/ManifestError.h"
#include "project/SourceCollector.h"

#include <filesystem>
#include <string>
#include <system_error>

namespace scrap::Command {

/**
 * @brief Describe why the dependencies of a project could not be resolved,
 *        and what to do next.
 *
 * The first line states the cause and names the dependency, the project
 * that asks for it, and where it was looked for, or the project directory
 * when that cannot be resolved; a manifest of a dependency
 * that cannot be read is shown as scrap::Project::describe() renders it. A
 * "hint: ..." line with the next step follows.
 *
 * @param error Error returned by scrap::Project::resolveDependencyGraph().
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderDependencyGraphError(const Project::DependencyGraphError& error);

/**
 * @brief Describe why scrap.lock could not be read, and what to do next.
 *
 * @param error Error returned by scrap::Project::loadLockfile().
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderLockfileError(const Project::ManifestError& error);

/**
 * @brief Describe why scrap.lock could not be written or removed, and what
 *        to do next.
 *
 * @param code What scrap::Project::storeLockfile() returned.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderLockfileWriteFailure(const std::error_code& code);

/**
 * @brief Describe that another command changed scrap.lock before this one
 *        could write it, and what to do next.
 *
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderLockfileChangedMeanwhile();

/**
 * @brief Describe that scrap.lock has to be updated while it is locked, with
 *        the dependencies it does not hold as the project has them.
 *
 * @param before What scrap.lock holds.
 * @param after What it would hold, which differs.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderLockfileOutdated(const Project::Lockfile& before, const Project::Lockfile& after);

/**
 * @brief The hint that scrap.lock is updated by running the command once
 *        without --locked.
 *
 * @return One line for standard error, ending in a newline.
 */
[[nodiscard]] std::string lockedHint();

/**
 * @brief Describe a standard the project of a dependency states that the
 *        compiler in use cannot build, and what to do next.
 *
 * @param compiler The compiler that was asked for, absolute.
 * @param standard The standard the manifest of the dependency states.
 * @param dependency The dependency whose target is compiled at it.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderUnsupportedStandard(const std::filesystem::path& compiler,
                                                    Project::LanguageStandard standard,
                                                    const Project::DependencyPlacement& dependency);

/**
 * @brief Describe a C standard the project of a dependency states that the
 *        C compiler in use cannot build, as the C++ one is described.
 *
 * @param compiler The C compiler that was asked for, absolute.
 * @param standard The C standard the manifest of the dependency states.
 * @param dependency The dependency whose target is compiled at it.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderUnsupportedStandard(const std::filesystem::path& compiler,
                                                    Project::CStandard standard,
                                                    const Project::DependencyPlacement& dependency);

}  // namespace scrap::Command
