#include "cmake/InstalledLibraries.h"

#include "cmake/CmakeBuild.h"
#include "file/WholeFile.h"
#include "json/JsonParser.h"
#include "json/JsonValue.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Cmake {

namespace {

constexpr std::string_view LibraryPrefix = "lib";
constexpr std::string_view LibrarySuffix = ".a";

/**
 * Where the build kept in @p directory installs its libraries.
 */
std::filesystem::path libraryDirectory(const std::filesystem::path& directory)
{
    return installDirectory(directory) / "lib";
}

/**
 * The names the static libraries in @p directory go by, sorted.
 */
std::vector<std::string> librariesIn(const std::filesystem::path& directory)
{
    std::vector<std::string> names;
    std::error_code ec;
    for (auto entry = std::filesystem::directory_iterator{ directory, ec }; ! ec && (entry != std::filesystem::directory_iterator{}); entry.increment(ec)) {
        const std::string file = entry->path().filename().string();
        if (file.starts_with(LibraryPrefix) && file.ends_with(LibrarySuffix) && (file.size() > LibraryPrefix.size() + LibrarySuffix.size())) {
            names.push_back(file.substr(LibraryPrefix.size(), file.size() - LibraryPrefix.size() - LibrarySuffix.size()));
        }
    }
    std::ranges::sort(names);
    return names;
}

/**
 * The JSON value @p file holds, or nothing.
 */
std::optional<Json::Value> readJson(const std::filesystem::path& file)
{
    const auto text = File::readWholeFile(file);
    if (! text.has_value()) {
        return std::nullopt;
    }
    auto value = Json::parse(*text);
    return value.has_value() ? std::optional{ std::move(*value) } : std::nullopt;
}

/**
 * The index CMake wrote last in @p replies, which is the one its name sorts
 * last, or nothing.
 */
std::optional<std::filesystem::path> lastIndex(const std::filesystem::path& replies)
{
    std::optional<std::filesystem::path> last;
    std::error_code ec;
    for (auto entry = std::filesystem::directory_iterator{ replies, ec }; ! ec && (entry != std::filesystem::directory_iterator{}); entry.increment(ec)) {
        if (entry->path().filename().string().starts_with("index-") && (! last.has_value() || (*last < entry->path()))) {
            last = entry->path();
        }
    }
    return last;
}

/**
 * The file below @p replies that @p value names as its jsonFile, read.
 */
std::optional<Json::Value> follow(const std::filesystem::path& replies, const Json::Value& value)
{
    const std::string* const file = value.stringMember("jsonFile");
    return (file != nullptr) ? readJson(replies / *file) : std::nullopt;
}

/**
 * Where CMake writes its replies to the queries of the build kept in
 * @p directory.
 */
std::filesystem::path replyDirectory(const std::filesystem::path& directory)
{
    return binaryDirectory(directory) / ".cmake/api/v1/reply";
}

/**
 * The targets of the build kept in @p directory, as CMake lists them.
 */
std::vector<Json::Value> targetsOf(const std::filesystem::path& directory)
{
    const std::filesystem::path replies = replyDirectory(directory);
    const auto index = lastIndex(replies).and_then(readJson);
    const Json::Value* const reply = index.has_value() ? index->member("reply") : nullptr;
    const Json::Value* const reference = (reply != nullptr) ? reply->member("codemodel-v2") : nullptr;
    const auto model = (reference != nullptr) ? follow(replies, *reference) : std::nullopt;
    const Json::Value* const configurations = model.has_value() ? model->member("configurations") : nullptr;
    if ((configurations == nullptr) || (configurations->asArray() == nullptr)) {
        return {};
    }
    std::vector<Json::Value> targets;
    for (const Json::Value& configuration : *configurations->asArray()) {
        const Json::Value* const listed = configuration.member("targets");
        if ((listed != nullptr) && (listed->asArray() != nullptr)) {
            targets.insert(targets.end(), listed->asArray()->begin(), listed->asArray()->end());
        }
    }
    return targets;
}

/**
 * The file the target @p name of the build kept in @p directory builds, by
 * its name alone, or nothing.
 */
std::optional<std::string> fileOfTarget(const std::filesystem::path& directory, const std::string_view name)
{
    for (const Json::Value& listed : targetsOf(directory)) {
        const std::string* const target = listed.stringMember("name");
        if ((target == nullptr) || (*target != name)) {
            continue;
        }
        const auto described = follow(replyDirectory(directory), listed);
        const std::string* const file = described.has_value() ? described->stringMember("nameOnDisk") : nullptr;
        return (file != nullptr) ? std::optional{ *file } : std::nullopt;
    }
    return std::nullopt;
}

/**
 * The static library that goes by @p name, or nothing.
 */
std::optional<std::filesystem::path> findLibrary(const std::filesystem::path& directory, const std::string& name)
{
    std::error_code ec;
    std::filesystem::path file = libraryDirectory(directory) / (std::string{ LibraryPrefix } + name + std::string{ LibrarySuffix });
    if (std::filesystem::exists(file, ec)) {
        return file;
    }
    const auto built = fileOfTarget(directory, name);
    if (! built.has_value() || ! built->ends_with(LibrarySuffix)) {
        return std::nullopt;
    }
    file = libraryDirectory(directory) / *built;
    return std::filesystem::exists(file, ec) ? std::optional{ file } : std::nullopt;
}

}  // anonymous namespace

std::expected<std::vector<std::filesystem::path>, LibraryNotInstalled> findLibraries(const std::filesystem::path& directory, const std::vector<std::string>& names)
{
    std::vector<std::filesystem::path> files;
    for (const std::string& name : names) {
        auto file = findLibrary(directory, name);
        if (! file.has_value()) {
            return std::unexpected(LibraryNotInstalled{ .name = name, .installed = librariesIn(libraryDirectory(directory)) });
        }
        files.push_back(std::move(*file));
    }
    return files;
}

}  // namespace scrap::Cmake
