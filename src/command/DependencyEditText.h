#pragma once

#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/ManifestEdit.h"
#include "project/ManifestError.h"

#include <string>
#include <string_view>
#include <vector>

namespace scrap::Command {

/**
 * @brief Describe that scrap.toml declares the dependency @p name already, and
 *        what to do next.
 *
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderAlreadyDeclared(std::string_view name);

/**
 * @brief Describe why scrap.toml cannot declare the dependency @p name as it
 *        was asked for.
 *
 * @param name The name as it was typed.
 * @param error What reading the manifest with it reports. Its position is left
 *              out, as no file holds that manifest.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderUndeclarable(std::string_view name, const Project::ManifestError& error);

/**
 * @brief Describe that scrap.toml writes its dependencies in a form that
 *        scrap does not edit, and what to do next.
 *
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderNotEditable();

/**
 * @brief Tell that the dependency @p name was added, with what else changed in
 *        scrap.lock.
 *
 * @param name The dependency.
 * @param before What scrap.lock held.
 * @param after What it holds now.
 * @return One line for each dependency, ending in a newline.
 */
[[nodiscard]] std::string renderAddition(std::string_view name, const Project::Lockfile& before, const Project::Lockfile& after);

/**
 * @brief Warn that nothing says how to build a dependency that was added, and
 *        tell what to write next.
 *
 * @param request The dependency, with where its files are.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderAddedWithoutBuild(const Project::DependencyRequest& request);

/**
 * @brief Tell how to add the dependency @p name, which another declaration
 *        builds in a way that the command does not write.
 *
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderBuildWrittenByHand(std::string_view name);

/**
 * @brief Describe that scrap.toml declares no dependency @p name to remove,
 *        and what to do next.
 *
 * @param name The name as it was typed.
 * @param lockfile What scrap.lock holds, which tells whether another
 *                 dependency uses it.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderNotDeclared(std::string_view name, const Project::Lockfile& lockfile);

/**
 * @brief Tell that the dependency @p name was removed, with what else changed
 *        in scrap.lock, or that scrap.lock keeps it for another dependency.
 *
 * @param name The dependency.
 * @param before What scrap.lock held.
 * @param after What it holds now.
 * @return One line for each dependency, ending in a newline.
 */
[[nodiscard]] std::string renderRemoval(std::string_view name, const Project::Lockfile& before, const Project::Lockfile& after);

/**
 * @brief Tell where the comments next to the dependency @p name, which was
 *        removed, are still in scrap.toml.
 *
 * @param name The dependency.
 * @param comments The lines of each in the file as it is now.
 * @return One line for each comment, ending in a newline; nothing for none.
 */
[[nodiscard]] std::string renderCommentsKept(std::string_view name, const std::vector<Project::LineRange>& comments);

}  // namespace scrap::Command
