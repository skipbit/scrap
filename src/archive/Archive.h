#pragma once

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <system_error>

namespace scrap::Archive {

/**
 * @brief The archive could not be read or unpacked.
 */
struct NotUnpacked {
    std::string reason;    ///< Why, in words such as "the archive is corrupt".
    std::error_code code;  ///< What the operating system reported, when it reported anything.
};

/**
 * @brief Extract the tar archive in the xz or gzip file @p file into the
 *        existing directory @p directory.
 *
 * The compression is told by the first bytes of the file, not by its name.
 *
 * @return Nothing on success, or why it could not be unpacked.
 */
[[nodiscard]] std::expected<void, NotUnpacked> unpack(const std::filesystem::path& file, const std::filesystem::path& directory);

}  // namespace scrap::Archive
