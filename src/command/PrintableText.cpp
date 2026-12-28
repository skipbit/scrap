#include "command/PrintableText.h"

#include "command/Utf8.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace scrap::Command {

namespace {

/**
 * Append @p byte to @p text as \xNN.
 */
void appendEscaped(const unsigned char byte, std::string& text)
{
    static constexpr std::string_view HexDigits = "0123456789ABCDEF";
    text += "\\x";
    text += HexDigits[byte >> 4U];
    text += HexDigits[byte & 0x0FU];
}

/**
 * Whether the well-formed character @p codePoint is escaped byte by byte: a
 * C1 control character, which a terminal in an eight-bit locale acts on, or
 * a character that changes the direction text is shown in, the twelve the
 * Unicode Standard gives the Bidi_Control property.
 */
bool isEscapedCharacter(const char32_t codePoint)
{
    const bool isC1 = ((codePoint >= 0x80U) && (codePoint <= 0x9FU));
    const bool isMark = ((codePoint == 0x061CU) || (codePoint == 0x200EU) || (codePoint == 0x200FU));
    const bool isEmbeddingOrOverride = ((codePoint >= 0x202AU) && (codePoint <= 0x202EU));
    const bool isIsolate = ((codePoint >= 0x2066U) && (codePoint <= 0x2069U));
    return isC1 || isMark || isEmbeddingOrOverride || isIsolate;
}

/**
 * Whether @p byte, an ASCII one, is laid out or quoted in a program's output
 * and kept there.
 */
bool keptInOutput(const unsigned char byte)
{
    return (byte == '\n') || (byte == '\t') || (byte == '\\');
}

/**
 * A byte outside ASCII is kept only as part of a well-formed UTF-8 sequence
 * that is neither a C1 control character nor a character that changes the
 * direction of text. A lone byte in that range is escaped, since a terminal
 * in an eight-bit locale acts on 0x80 to 0x9F as controls. The bytes
 * keptInOutput() names are kept too when @p isOutput says so.
 */
std::string escapeText(const std::string_view text, const bool isOutput)
{
    std::string result;
    std::size_t index = 0;
    while (index < text.size()) {
        const auto byte = static_cast<unsigned char>(text[index]);
        if (byte < 0x80U) {
            const bool escaped = ((byte < 0x20U) || (byte == 0x7FU) || (text[index] == '\\'));
            if (escaped && ! (isOutput && keptInOutput(byte))) {
                appendEscaped(byte, result);
            } else {
                result += text[index];
            }
            ++index;
            continue;
        }

        const auto character = utf8CharacterAt(text, index);
        if (! character.has_value()) {
            appendEscaped(byte, result);
            ++index;
            continue;
        }
        const std::string_view sequence = text.substr(index, character->length);
        if (isEscapedCharacter(character->codePoint)) {
            for (const char each : sequence) {
                appendEscaped(static_cast<unsigned char>(each), result);
            }
        } else {
            result += sequence;
        }
        index += sequence.size();
    }
    return result;
}

}  // anonymous namespace

std::string printableText(const std::string_view text)
{
    return escapeText(text, false);
}

std::string printableLines(const std::string_view text)
{
    return escapeText(text, true);
}

std::string printablePath(const std::filesystem::path& path)
{
    return printableText(path.string());
}

std::string printableName(const std::string_view name)
{
    std::string result;
    for (const char ch : name) {
        const auto byte = static_cast<unsigned char>(ch);
        if ((byte >= 0x20U) && (byte < 0x7FU) && (ch != '\\')) {
            result += ch;
        } else {
            appendEscaped(byte, result);
        }
    }
    return result;
}

std::string printableEcho(const std::string_view text)
{
    if (text.size() <= EchoedValueLimit) {
        return printableName(text);
    }
    return printableName(text.substr(0, EchoedValueLimit)) + "...";
}

std::string printableTypedEcho(const std::string_view text)
{
    if (text.size() <= EchoedValueLimit) {
        return printableText(text);
    }
    return printableText(text.substr(0, EchoedValueLimit)) + "...";
}

}  // namespace scrap::Command
