#include "support/Crc32.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace scrap::TestSupport {

namespace {

constexpr std::uint32_t Crc32Polynomial = 0xEDB88320U;

}  // anonymous namespace

std::uint32_t crc32(const std::string_view bytes)
{
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const char byte : bytes) {
        crc ^= static_cast<unsigned char>(byte);
        for (int bit = 0; bit < 8; ++bit) {
            crc = ((crc & 1U) != 0U) ? ((crc >> 1U) ^ Crc32Polynomial) : (crc >> 1U);
        }
    }
    return ~crc;
}

std::string littleEndian(const std::uint32_t value)
{
    std::string bytes;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        bytes += static_cast<char>((value >> shift) & 0xFFU);
    }
    return bytes;
}

}  // namespace scrap::TestSupport
