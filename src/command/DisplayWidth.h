#pragma once

#include <cstddef>
#include <string_view>

namespace scrap::Command {

/**
 * @brief How many columns of a terminal @p text takes.
 *
 * @param text Text as printableText() makes it, which holds no character a
 *        terminal acts on.
 */
[[nodiscard]] std::size_t displayWidth(std::string_view text);

}  // namespace scrap::Command
