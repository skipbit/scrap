#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

namespace scrap::Command {

/**
 * @brief A character of UTF-8 text.
 */
struct Utf8Character {
    char32_t codePoint;
    std::size_t length;  ///< How many bytes encode it.
};

/**
 * @brief The character whose bytes start at @p index of @p text, or nothing
 *        when the bytes there form no well-formed UTF-8 sequence.
 *
 * The ranges are those of the table of well-formed byte sequences in the
 * Unicode Standard, which rules out an encoding longer than it needs to be,
 * a surrogate and a value above U+10FFFF.
 */
[[nodiscard]] std::optional<Utf8Character> utf8CharacterAt(std::string_view text, std::size_t index);

}  // namespace scrap::Command
