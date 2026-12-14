#pragma once

#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"

namespace scrap::Command {

/**
 * @brief What obtains the archive of each fetched dependency from the store
 *        below the scrap home.
 *
 * A dependency whose manifest states no sha256 is still used, and a warning
 * on standard error gives the one its archive has.
 *
 * @param env The environment of the command, read for the scrap home and the
 *            root certificates.
 */
[[nodiscard]] Project::ArchiveObtainer archiveObtainerFor(const RuntimeEnvironment& env);

}  // namespace scrap::Command
