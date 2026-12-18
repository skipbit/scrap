#pragma once

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace scrap::Archive {

/**
 * @brief The archive could not be read or unpacked.
 */
struct NotUnpacked {
    std::string reason;                      ///< Why, in words such as "the archive is corrupt".
    std::error_code code;                    ///< What the operating system reported, when the archive is not at fault.
    std::optional<std::uint64_t> sizeLimit;  ///< The size limit the tar archive went past, when it went past it.
};

/**
 * @brief Extract the tar archive in the xz or gzip file @p file into the
 *        existing directory @p directory.
 *
 * The compression is told by the first bytes of the file, not by its name. A
 * tar archive of more than @p sizeLimit bytes is not unpacked to its end.
 *
 * @return Nothing on success, or why it could not be unpacked.
 */
[[nodiscard]] std::expected<void, NotUnpacked> unpack(const std::filesystem::path& file, const std::filesystem::path& directory, std::uint64_t sizeLimit);

}  // namespace scrap::Archive
