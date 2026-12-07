#pragma once

#include "project/DependencyGraph.h"
#include "project/ManifestError.h"

#include <string>
#include <system_error>

namespace scrap::Command {

/**
 * @brief Describe why the dependencies of a project could not be resolved,
 *        and what to do next.
 *
 * The first line states the cause and names the dependency, the project
 * that asks for it, and where it was looked for; a manifest of a dependency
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

}  // namespace scrap::Command
