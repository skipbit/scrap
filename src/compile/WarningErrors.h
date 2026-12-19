#pragma once

#include <string>
#include <string_view>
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

/**
 * @brief The names of the warnings a compiler made errors of, such as
 *        "unused-variable".
 *
 * Each is what follows -Wno-error= in the flag that has it stay a warning,
 * also after a -Werror.
 *
 * @param output What the compiler wrote, without colour.
 * @return The names, each once, in the order they are first written.
 */
[[nodiscard]] std::vector<std::string> warningsMadeErrors(std::string_view output);

}  // namespace scrap::Compile
