#include "support/StoredGz.h"

#include "support/Crc32.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace scrap::TestSupport {

namespace {

constexpr std::size_t LargestBlock = 65535;

/** @p value as two bytes, the least significant first. */
std::string littleEndian16(const std::size_t value)
{
    return { static_cast<char>(value & 0xFFU), static_cast<char>((value >> 8U) & 0xFFU) };
}

/** Deflate data that holds @p content in stored blocks, the last one marked final. */
std::string storedBlocks(const std::string_view content)
{
    std::string blocks;
    std::size_t offset = 0;
    while (true) {
        const std::string_view piece = content.substr(offset, LargestBlock);
        offset += piece.size();
        const bool last = offset == content.size();
        blocks += last ? '\x01' : '\x00';
        blocks += littleEndian16(piece.size());
        blocks += littleEndian16(~piece.size());
        blocks += piece;
        if (last) {
            return blocks;
        }
    }
}

}  // anonymous namespace

std::string storedGz(const std::string_view content)
{
    // Deflate, no flags, no time, no extra flags, Unix.
    std::string file{ "\x1F\x8B\x08\x00\x00\x00\x00\x00\x00\x03", 10 };
    file += storedBlocks(content);
    file += littleEndian(crc32(content));
    file += littleEndian(static_cast<std::uint32_t>(content.size()));
    return file;
}

}  // namespace scrap::TestSupport
