#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace scrap::Mold {

/// How the molds of a channel are laid out, as a message names it.
inline constexpr const char* ChannelLayout = "<name>/<version>/mold.toml";

/**
 * @brief Where a mold is in its channel.
 */
struct MoldPlace {
    std::filesystem::path channel;
    std::string package;  ///< The name of the directory of the package.
    std::string version;  ///< The name of the directory of the version.
};

/**
 * @brief The place of the mold in @p moldFile, as ChannelLayout lays it out.
 */
[[nodiscard]] MoldPlace placeOf(const std::filesystem::path& moldFile);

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
