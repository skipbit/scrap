#include "command/Utf8.h"

#include <cstddef>
#include <string_view>

namespace scrap::Command {

std::size_t utf8SequenceLength(std::string_view text, const std::size_t index)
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

char32_t codePointOf(const std::string_view sequence)
{
    char32_t codePoint = static_cast<unsigned char>(sequence.front()) & (0x7FU >> sequence.size());
    for (const char ch : sequence.substr(1)) {
        codePoint = (codePoint << 6U) | (static_cast<unsigned char>(ch) & 0x3FU);
    }
    return codePoint;
}

}  // namespace scrap::Command
