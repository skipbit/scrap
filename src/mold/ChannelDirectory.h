#pragma once

#include <expected>
#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>

namespace scrap::Mold {

/**
 * @brief A directory whose entries could not be listed.
 */
struct UnreadableDirectory {
    std::filesystem::path path;
    std::error_code code;
};

/**
 * @brief The molds of the channel in @p directory, each at
 *        <package>/<version>/mold.toml, in the order of their paths.
 *
 * A version directory without the file is listed all the same, so that
 * reading the mold tells that it is missing. Entries whose names start with a
 * dot are left out, and so are files beside the directories of packages.
 */
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, UnreadableDirectory> moldFilesIn(const std::filesystem::path& directory);

/**
 * @brief Whether the channel in @p directory has a mold of the package @p name.
 */
[[nodiscard]] bool hasPackage(const std::filesystem::path& directory, std::string_view name);

}  // namespace scrap::Mold
