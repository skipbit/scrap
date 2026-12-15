#pragma once

#include "project/DependencyGraph.h"
#include "store/UrlStore.h"

namespace scrap::Command {

/**
 * @brief Why the store could not hold the archive of a fetched dependency, and
 *        what to do about it.
 */
[[nodiscard]] Project::ArchiveNotObtained describeStoreFailure(const Store::UrlStoreError& error);

}  // namespace scrap::Command
