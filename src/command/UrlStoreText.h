#pragma once

#include "project/DependencyGraph.h"
#include "store/SourceEntries.h"
#include "store/UrlStore.h"

namespace scrap::Command {

/**
 * @brief Why the store could not hold the archive of a fetched dependency, and
 *        what to do about it.
 */
[[nodiscard]] Project::SourceNotObtained describeStoreFailure(const Store::UrlStoreError& error);

/**
 * @brief Why something in the store could not be written, and what to do
 *        about it.
 */
[[nodiscard]] Project::SourceNotObtained describeUnwrittenStore(const Store::StoreNotWritable& error);

}  // namespace scrap::Command
