#include "command/Utf8.h"

#include <cstddef>
#include <optional>
#include <string_view>

namespace scrap::Command {

namespace {

/**
 * The length of the well-formed sequence of more than one byte starting at
 * @p index, or 0 when the bytes there do not form one.
 */
std::size_t longSequenceLength(std::string_view text, const std::size_t index)
{
    const auto lead = static_cast<unsigned char>(text[index]);
    std::size_t length = 0;
    unsigned char secondLowest = 0x80U;
    unsigned char secondHighest = 0xBFU;
    if ((lead >= 0xC2U) && (lead <= 0xDFU)) {
        length = 2;
    } else if ((lead >= 0xE0U) && (lead <= 0xEFU)) {
        length = 3;
        if (lead == 0xE0U) {
            secondLowest = 0xA0U;
        } else if (lead == 0xEDU) {
            secondHighest = 0x9FU;
        }
    } else if ((lead >= 0xF0U) && (lead <= 0xF4U)) {
        length = 4;
        if (lead == 0xF0U) {
            secondLowest = 0x90U;
        } else if (lead == 0xF4U) {
            secondHighest = 0x8FU;
        }
    }
    if ((length == 0) || ((index + length) > text.size())) {
        return 0;
    }
    const auto second = static_cast<unsigned char>(text[index + 1]);
    if ((second < secondLowest) || (second > secondHighest)) {
        return 0;
    }
    for (std::size_t offset = 2; offset < length; ++offset) {
        if ((static_cast<unsigned char>(text[index + offset]) & 0xC0U) != 0x80U) {
            return 0;
        }
    }
    return length;
}

/**
 * The code point @p sequence, a well-formed one of more than one byte, encodes.
 */
char32_t codePointOf(const std::string_view sequence)
{
    char32_t codePoint = static_cast<unsigned char>(sequence.front()) & (0x7FU >> sequence.size());
    for (const char ch : sequence.substr(1)) {
        codePoint = (codePoint << 6U) | (static_cast<unsigned char>(ch) & 0x3FU);
    }
    return codePoint;
}

}  // anonymous namespace

std::optional<Utf8Character> utf8CharacterAt(const std::string_view text, const std::size_t index)
{
    const auto lead = static_cast<unsigned char>(text[index]);
    if (lead < 0x80U) {
        return Utf8Character{ .codePoint = lead, .length = 1 };
    }
    const std::size_t length = longSequenceLength(text, index);
    if (length == 0) {
        return std::nullopt;
    }
    return Utf8Character{ .codePoint = codePointOf(text.substr(index, length)), .length = length };
}

}  // namespace scrap::Command
