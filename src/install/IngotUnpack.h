#pragma once

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <system_error>

namespace scrap::Install {

/**
 * @brief The ingot could not be read or unpacked, or holds no usable toolchain.
 */
struct IngotNotUnpacked {
    std::string reason;
    std::error_code code;  ///< What the operating system reported, when the ingot is not at fault.
};

/**
 * @brief Decode the xz file @p ingot and extract the archive in it into the
 *        existing directory @p directory.
 *
 * An archive of more than @p sizeLimit bytes is not extracted to its end.
 *
 * @return Nothing on success, or why it could not be unpacked.
 */
[[nodiscard]] std::expected<void, IngotNotUnpacked> unpack(const std::filesystem::path& ingot, const std::filesystem::path& directory, std::uint64_t sizeLimit);

}  // namespace scrap::Install
