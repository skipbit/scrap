#include "digest/DigestText.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace scrap::Digest {

namespace {

constexpr std::size_t Sha256HexLength = 64;
constexpr std::size_t Sha1HexLength = 40;

bool isLowercaseHex(const char c)
{
    return ((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'f'));
}

}  // anonymous namespace

bool isSha256Hex(const std::string_view text)
{
    return (text.size() == Sha256HexLength) && std::ranges::all_of(text, isLowercaseHex);
}

bool isSha256Digest(const std::string_view text)
{
    return text.starts_with(Sha256Prefix) && isSha256Hex(text.substr(Sha256Prefix.size()));
}

std::string sha256Digest(const std::string_view hex)
{
    return std::string{ Sha256Prefix }.append(hex);
}

std::optional<std::string> sha256HexOf(const std::string_view digest)
{
    if (! isSha256Digest(digest)) {
        return std::nullopt;
    }
    return std::string{ digest.substr(Sha256Prefix.size()) };
}

bool isCommitId(const std::string_view text)
{
    return ((text.size() == Sha1HexLength) || (text.size() == Sha256HexLength)) && std::ranges::all_of(text, isLowercaseHex);
}

}  // namespace scrap::Digest
