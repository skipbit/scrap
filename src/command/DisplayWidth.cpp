#include "command/DisplayWidth.h"

#include "command/CharacterWidthRanges.h"
#include "command/Utf8.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string_view>

namespace scrap::Command {

namespace {

bool isIn(const std::span<const CharacterRange> ranges, const char32_t character)
{
    return std::ranges::any_of(ranges, [character](const CharacterRange& range) {
        return (range.first <= character) && (character <= range.last);
    });
}

std::size_t widthOf(const char32_t character)
{
    if (isIn(ZeroWidthRanges, character)) {
        return 0;
    }
    return isIn(DoubleWidthRanges, character) ? 2 : 1;
}

}  // anonymous namespace

std::size_t displayWidth(const std::string_view text)
{
    std::size_t width = 0;
    std::size_t index = 0;
    while (index < text.size()) {
        const auto character = utf8CharacterAt(text, index);
        width += character.has_value() ? widthOf(character->codePoint) : 1;
        index += character.has_value() ? character->length : 1;
    }
    return width;
}

}  // namespace scrap::Command
