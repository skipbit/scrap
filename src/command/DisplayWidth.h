#pragma once

#include <cstddef>
#include <string_view>

namespace scrap::Command {

/**
 * @brief How many columns of a terminal @p text takes.
 *
 * A byte that is part of no well-formed UTF-8 sequence counts as one column.
 *
 * @param text Text that holds no character a terminal acts on, such as what
 *        printableText() returns.
 */
[[nodiscard]] std::size_t displayWidth(std::string_view text);

}  // namespace scrap::Command
