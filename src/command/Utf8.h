#pragma once

#include <cstddef>
#include <string_view>

namespace scrap::Command {

/**
 * @brief The length of the well-formed UTF-8 sequence starting at @p index, or
 *        0 when the bytes there do not form one.
 *
 * The ranges are those of the table of well-formed byte sequences in the
 * Unicode Standard, which rules out an encoding longer than it needs to be,
 * a surrogate and a value above U+10FFFF.
 */
[[nodiscard]] std::size_t utf8SequenceLength(std::string_view text, std::size_t index);

/**
 * @brief The code point the well-formed sequence @p sequence encodes.
 */
[[nodiscard]] char32_t codePointOf(std::string_view sequence);

}  // namespace scrap::Command
