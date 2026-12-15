#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace scrap::TestSupport {

/**
 * @brief The CRC-32 that xz and gzip check their content with.
 */
[[nodiscard]] std::uint32_t crc32(std::string_view bytes);

/**
 * @brief @p value as four bytes, the least significant first.
 */
[[nodiscard]] std::string littleEndian(std::uint32_t value);

}  // namespace scrap::TestSupport
