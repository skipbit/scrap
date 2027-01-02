#include "json/JsonText.h"

#include "json/JsonValue.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

namespace scrap::Json {

namespace {

constexpr std::size_t IndentWidth = 2;

void append(std::string& out, const Value& value, std::size_t depth);

/**
 * Append @p items between @p open and @p close, each on a line of its own one
 * level below @p depth, written by @p appendItem.
 */
template <typename Items, typename AppendItem>
void appendLines(std::string& out, const char open, const Items& items, const char close, const std::size_t depth, const AppendItem& appendItem)
{
    out += open;
    bool first = true;
    for (const auto& item : items) {
        out += first ? "\n" : ",\n";
        out.append((depth + 1) * IndentWidth, ' ');
        appendItem(item);
        first = false;
    }
    if (! first) {
        out += '\n';
        out.append(depth * IndentWidth, ' ');
    }
    out += close;
}

/**
 * Append @p value, whose first line is at @p depth.
 */
void append(std::string& out, const Value& value, const std::size_t depth)  // NOLINT(misc-no-recursion) - a value holds values
{
    std::visit([&](const auto& data) {
        using T = std::decay_t<decltype(data)>;
        if constexpr (std::is_same_v<T, Null>) {
            out += "null";
        } else if constexpr (std::is_same_v<T, bool>) {
            out += data ? "true" : "false";
        } else if constexpr (std::is_same_v<T, Number>) {
            out += data.text;
        } else if constexpr (std::is_same_v<T, std::string>) {
            out += quoted(data);
        } else if constexpr (std::is_same_v<T, Array>) {
            appendLines(out, '[', data, ']', depth, [&](const Value& item) {
                append(out, item, depth + 1);
            });
        } else {
            appendLines(out, '{', data, '}', depth, [&](const Member& member) {
                out += quoted(member.name) + ": ";
                append(out, member.value, depth + 1);
            });
        }
    }, value.data);
}

}  // anonymous namespace

std::string quoted(const std::string_view text)
{
    static constexpr std::string_view HexDigits = "0123456789abcdef";
    std::string out{ '"' };
    for (const char ch : text) {
        const unsigned byte = static_cast<unsigned char>(ch);
        if ((ch == '"') || (ch == '\\')) {
            out += '\\';
            out += ch;
        } else if (byte < 0x20U) {
            out += "\\u00";
            out += HexDigits[byte >> 4U];
            out += HexDigits[byte & 0x0FU];
        } else {
            out += ch;
        }
    }
    out += '"';
    return out;
}

std::string toText(const Value& value)
{
    std::string out;
    append(out, value, 0);
    return out;
}

}  // namespace scrap::Json
