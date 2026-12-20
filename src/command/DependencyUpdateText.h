#pragma once

#include "project/DependencyGraph.h"
#include "project/Lockfile.h"

#include <optional>
#include <string>
#include <string_view>

namespace scrap::Command {

/**
 * @brief Describe why the dependency @p name cannot be updated, and what to
 *        do next.
 *
 * Only a git dependency that names a tag, a branch or the default branch has
 * a commit to move to.
 *
 * @param name The name as typed.
 * @param before What scrap.lock holds. A dependency it holds that @p graph no
 *               longer has is no error.
 * @param graph The dependencies of the project.
 * @return Text for standard error, each line ending in a newline, or nothing
 *         when the dependency can be updated.
 */
[[nodiscard]] std::optional<std::string> renderUpdateRefusal(std::string_view name, const Project::Lockfile& before, const Project::DependencyGraph& graph);

/**
 * @brief Describe that dependencies and the toolchain cannot be updated at
 *        once.
 */
[[nodiscard]] std::string renderToolchainUpdatedAlone();

/**
 * @brief Describe that the project names no toolchain to update.
 */
[[nodiscard]] std::string renderNoToolchainToUpdate();

/**
 * @brief Tell what an update changes in scrap.lock, a line for the toolchain
 *        and for each dependency, or that it changes nothing.
 *
 * @param before What scrap.lock held.
 * @param after What it holds now.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderLockfileChanges(const Project::Lockfile& before, const Project::Lockfile& after);

}  // namespace scrap::Command
