#pragma once

#include <cstddef>
#include <string_view>

namespace scrap::Compile {

/**
 * @brief How many warnings there are in what a compiler wrote.
 *
 * @param output What it wrote, in English and without colour. The source a
 *               diagnostic quotes is not counted, whatever it says.
 */
[[nodiscard]] std::size_t countWarnings(std::string_view output);

}  // namespace scrap::Compile
