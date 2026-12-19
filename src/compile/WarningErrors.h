#pragma once

#include <string>
#include <vector>

namespace scrap::Compile {

/**
 * @brief Compile flags without what makes errors of warnings.
 *
 * -Werror and -pedantic-errors are left out. -Werror=<name> also turns the
 * warning on, so it becomes -W<name>. Every warning is still written.
 *
 * @param flags The flags as a manifest states them.
 * @return The other flags as they are, in their order.
 */
[[nodiscard]] std::vector<std::string> withoutWarningErrors(const std::vector<std::string>& flags);

}  // namespace scrap::Compile
