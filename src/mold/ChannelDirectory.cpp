#include "mold/ChannelDirectory.h"

#include "mold/Mold.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace scrap::Mold {

namespace {

/**
 * The directories directly in @p directory but those whose names start with a
 * dot, in the order of their names.
 */
std::expected<std::vector<std::filesystem::path>, UnreadableDirectory> directoriesIn(const std::filesystem::path& directory)
{
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    std::filesystem::directory_iterator entry{ directory, ec };
    for (; ! ec && (entry != std::filesystem::directory_iterator{}); entry.increment(ec)) {
        std::error_code unknown;
        if (! entry->path().filename().string().starts_with('.') && entry->is_directory(unknown)) {
            found.push_back(entry->path());
        }
    }
    if (ec) {
        return std::unexpected(UnreadableDirectory{ .path = directory, .code = ec });
    }
    std::ranges::sort(found);
    return found;
}

}  // anonymous namespace

MoldPlace placeOf(const std::filesystem::path& moldFile)
{
    const std::filesystem::path version = moldFile.parent_path();
    const std::filesystem::path package = version.parent_path();
    return MoldPlace{ .channel = package.parent_path(), .package = package.filename().string(), .version = version.filename().string() };
}

std::expected<std::vector<std::filesystem::path>, UnreadableDirectory> moldFilesIn(const std::filesystem::path& directory)
{
    const auto packages = directoriesIn(directory);
    if (! packages.has_value()) {
        return std::unexpected(packages.error());
    }
    std::vector<std::filesystem::path> files;
    for (const std::filesystem::path& package : *packages) {
        const auto versions = directoriesIn(package);
        if (! versions.has_value()) {
            return std::unexpected(versions.error());
        }
        for (const std::filesystem::path& version : *versions) {
            files.push_back(version / MoldFileName);
        }
    }
    return files;
}

bool hasPackage(const std::filesystem::path& directory, const std::string_view name)
{
    const auto versions = directoriesIn(directory / name);
    return versions.has_value() && std::ranges::any_of(*versions, [](const std::filesystem::path& version) {
        std::error_code ec;
        return std::filesystem::is_regular_file(version / MoldFileName, ec);
    });
}

}  // namespace scrap::Mold
