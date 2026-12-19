#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Compile {

/**
 * @brief How many warnings there are in what a compiler wrote.
 *
 * @param output What it wrote, in English and without colour. The source a
 *               diagnostic quotes is not counted, whatever it says.
 */
[[nodiscard]] std::size_t countWarnings(std::string_view output);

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
