#pragma once

#include "command/DependencyOptions.h"
#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"

#include <expected>  // IWYU pragma: keep

namespace scrap::Command {

/**
 * @brief Obtain what @p source holds, to declare it as a dependency.
 *
 * The commit and the hash are those the lockfile fixes for the same name and
 * source, if any, and what the source holds now otherwise. Both are kept in
 * the store below the scrap home.
 *
 * @param env The environment of the command.
 * @param lockfile What scrap.lock holds; nothing fixed when there is none.
 * @param request The dependency to be declared.
 * @param source Where it is fetched from.
 * @return The archive with its hash, or the commit with its id.
 */
[[nodiscard]] std::expected<Project::FetchedContent, Project::SourceNotObtained> obtainContent(const RuntimeEnvironment& env,
                                                                                               const Project::Lockfile& lockfile,
                                                                                               const Project::DependencyRequest& request,
                                                                                               const Project::RemoteSource& source);

/**
 * @brief What obtains each fetched dependency from the store below the scrap
 *        home.
 *
 * A commit is the one the manifest names, or the one the lockfile fixes for
 * the same name, repository and tag or branch. Only when there is neither is
 * the repository asked for the commit the tag or branch stands for now.
 *
 * An archive must have the sha256 its manifest states. One whose manifest
 * states none must have the hash the lockfile fixes for the same name and
 * URL, if any. Such a dependency is still used, and a warning on standard
 * error gives the hash its archive has.
 *
 * A dependency the lockfile does not fix as its manifest declares it is an
 * error when the lockfile is locked, as is one the store does not hold when
 * offline. Neither asks the network first.
 *
 * @param env The environment of the command, read for the scrap home, the
 *            root certificates and where the git command is.
 * @param lockfile What scrap.lock holds; nothing fixed when there is none.
 * @param options What obtaining a dependency may not do.
 */
[[nodiscard]] Project::SourceObtainers sourceObtainersFor(const RuntimeEnvironment& env, const Project::Lockfile& lockfile, const DependencyOptions& options);

}  // namespace scrap::Command
