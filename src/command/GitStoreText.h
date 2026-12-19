#pragma once

#include "project/DependencyGraph.h"
#include "store/GitStore.h"

#include <string>

namespace scrap::Command {

/**
 * @brief Why a commit of a git dependency could not be obtained, and what to
 *        do about it.
 *
 * @param error What went wrong.
 * @param repository The URL of the dependency, to tell it from that of a
 *        submodule.
 */
[[nodiscard]] Project::SourceNotObtained describeGitFailure(const Store::GitStoreError& error, const std::string& repository);

}  // namespace scrap::Command
