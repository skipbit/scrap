#pragma once

#include <filesystem>
#include <system_error>

namespace scrap::File {

/**
 * @brief Make the files below @p to those below @p from.
 *
 * A file that holds the same bytes is left as it is, so its time tells when
 * it last changed. One with others is replaced, and what @p from does not
 * have is removed. A symbolic link is copied as the link it is. Neither an
 * empty directory nor a permission that differs is looked at.
 *
 * @return Nothing on success, or what the operating system reported.
 */
[[nodiscard]] std::error_code mirrorTree(const std::filesystem::path& from, const std::filesystem::path& to);

}  // namespace scrap::File
