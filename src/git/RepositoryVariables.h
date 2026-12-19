#pragma once

#include <string>
#include <vector>

namespace scrap::Git {

/**
 * @brief The variables that point git at a repository of the caller's, as when
 *        scrap runs from a git hook, or choose the form of a new one.
 *
 * Every program that may run git on files that are not the caller's goes
 * without them.
 */
[[nodiscard]] std::vector<std::string> repositoryVariables();

}  // namespace scrap::Git
