#pragma once

#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"

namespace scrap::Command {

/**
 * @brief What obtains the archive of each fetched dependency from the store
 *        below the scrap home.
 *
 * An archive must have the sha256 its manifest states. One whose manifest
 * states none must have the hash the lockfile fixes for the same name and
 * URL, if any. Such a dependency is still used, and a warning on standard
 * error gives the hash its archive has.
 *
 * @param env The environment of the command, read for the scrap home and the
 *            root certificates.
 * @param lockfile What scrap.lock holds; nothing fixed when there is none.
 */
[[nodiscard]] Project::ArchiveObtainer archiveObtainerFor(const RuntimeEnvironment& env, const Project::Lockfile& lockfile);

}  // namespace scrap::Command
