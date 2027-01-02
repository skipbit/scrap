#include "install/IndexCopy.h"

#include "fetch/FetchErrorText.h"
#include "fetch/UrlFetch.h"
#include "file/StagedFile.h"
#include "file/WholeFile.h"
#include "install/UtcTime.h"
#include "toolchain/ScrapHomeLayout.h"
#include "toolchain/ToolchainIndex.h"
#include "toolchain/ToolchainIndexParser.h"
#include "toolchain/ToolchainVersion.h"

#include <chrono>
#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <variant>

namespace scrap::Install {

namespace {

constexpr std::uint64_t IndexSizeLimit = std::uint64_t{ 16 } * 1024 * 1024;

/**
 * When @p file was last written, in UTC. Saving the index is the only thing that
 * writes the copy, so this is when it was fetched.
 */
std::optional<std::string> modificationTimeInUtc(const std::filesystem::path& file)
{
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(file, ec);
    if (ec) {
        return std::nullopt;
    }
    return utcText(std::chrono::time_point_cast<std::chrono::system_clock::duration>(std::chrono::file_clock::to_sys(written)));
}

std::expected<Toolchain::ToolchainIndex, Toolchain::ToolchainIndexError> readIndexFile(const std::filesystem::path& file, const Toolchain::ToolchainVersion& scrapVersion)
{
    const auto text = File::readWholeFile(file);
    if (! text.has_value()) {
        return std::unexpected(Toolchain::ToolchainIndexError{ .kind = Toolchain::ToolchainIndexErrorKind::Malformed, .message = "cannot read '" + file.string() + "'" });
    }
    return Toolchain::parseToolchainIndex(*text, scrapVersion);
}

/**
 * What the record beside a copy fetched from @p url says.
 */
std::string recordOf(const std::string& url)
{
    return url + "\n";
}

/**
 * Whether the saved copy is one of the index at @p location, as the record
 * beside it says.
 */
bool isCopyOf(const std::filesystem::path& scrapHome, const IndexLocation& location)
{
    const auto recorded = File::readWholeFile(Toolchain::indexCopySourceFile(scrapHome));
    if (! recorded.has_value()) {
        return false;
    }
    return (*recorded == recordOf(location.url)) || (location.formerUrl.has_value() && (*recorded == recordOf(*location.formerUrl)));
}

/**
 * The index the saved copy of @p source holds, standing in for one that could
 * not be obtained for @p failure.
 */
std::expected<ObtainedIndex, IndexFault> fallBackOnCopy(const std::filesystem::path& scrapHome, const IndexSource& source, const Toolchain::ToolchainVersion& scrapVersion, IndexUnavailable failure)
{
    auto saved = readSavedIndex(scrapHome, source.location, scrapVersion);
    if (! saved.has_value()) {
        return std::unexpected(std::move(saved.error()));
    }
    std::optional<SavedIndex>& copy = *saved;
    if (! copy.has_value()) {
        return std::unexpected(std::move(failure));
    }
    return ObtainedIndex{ .index = std::move(copy->index), .standIn = CopyStandingIn{ .fetchedAt = std::move(copy->fetchedAt), .reason = std::move(failure.reason) } };
}

/**
 * Save @p text, fetched from @p url, as the copy below @p scrapHome.
 *
 * @return Nothing once it is saved, or what could not be.
 */
std::optional<IndexNotSaved> saveCopy(const std::filesystem::path& scrapHome, const std::string& url, const std::string& text)
{
    const std::filesystem::path copy = Toolchain::indexCopyFile(scrapHome);
    std::error_code ec;
    std::filesystem::create_directories(copy.parent_path(), ec);
    auto staged = File::StagedFile::begin(copy);
    if (! staged.has_value()) {
        return IndexNotSaved{ .file = copy, .code = staged.error() };
    }
    if (const std::error_code failure = staged->append(text)) {
        return IndexNotSaved{ .file = copy, .code = failure };
    }
    // The record goes first, so a run stopped part way leaves a copy that
    // stands in for nothing.
    const std::filesystem::path sourceFile = Toolchain::indexCopySourceFile(scrapHome);
    std::filesystem::remove(sourceFile, ec);
    if (const std::error_code failure = staged->commit()) {
        return IndexNotSaved{ .file = copy, .code = failure };
    }
    if (const std::error_code failure = File::replaceFile(sourceFile, recordOf(url))) {
        return IndexNotSaved{ .file = sourceFile, .code = failure };
    }
    return std::nullopt;
}

}  // anonymous namespace

std::expected<std::optional<SavedIndex>, IndexFormatUnsupported> readSavedIndex(const std::filesystem::path& scrapHome,
                                                                                const IndexLocation& location,
                                                                                const Toolchain::ToolchainVersion& scrapVersion)
{
    const std::filesystem::path copy = Toolchain::indexCopyFile(scrapHome);
    std::error_code ec;
    if ((! std::filesystem::exists(copy, ec)) || (! isCopyOf(scrapHome, location))) {
        return std::nullopt;
    }
    auto index = readIndexFile(copy, scrapVersion);
    if (! index.has_value()) {
        if (index.error().kind == Toolchain::ToolchainIndexErrorKind::UnsupportedFormat) {
            return std::unexpected(IndexFormatUnsupported{ .format = std::move(index.error().message) });
        }
        return std::nullopt;
    }
    return SavedIndex{ .index = std::move(*index), .fetchedAt = modificationTimeInUtc(copy) };
}

std::expected<FetchedIndex, IndexFault> fetchIndex(const std::filesystem::path& scrapHome,
                                                   const IndexSource& source,
                                                   const Toolchain::ToolchainVersion& scrapVersion)
{
    auto text = Fetch::fetchToString({ .url = source.location.url, .certificateBundle = source.certificateBundle, .sizeLimit = IndexSizeLimit, .headers = {} });
    if (! text.has_value()) {
        return std::unexpected(IndexUnavailable{ .reason = Fetch::describeFetchError(text.error()), .fetchError = std::move(text.error()) });
    }

    auto index = Toolchain::parseToolchainIndex(*text, scrapVersion);
    if (! index.has_value()) {
        if (index.error().kind == Toolchain::ToolchainIndexErrorKind::UnsupportedFormat) {
            return std::unexpected(IndexFormatUnsupported{ .format = std::move(index.error().message) });
        }
        return std::unexpected(IndexUnavailable{ .reason = std::move(index.error().message), .fetchError = std::nullopt });
    }
    // An index that cannot be saved is still returned, for an install to use.
    if (auto notSaved = saveCopy(scrapHome, source.location.url, *text); notSaved.has_value()) {
        return FetchedIndex{ .index = std::move(*index), .fetchedAt = std::nullopt, .notSaved = std::move(notSaved) };
    }
    return FetchedIndex{ .index = std::move(*index), .fetchedAt = modificationTimeInUtc(Toolchain::indexCopyFile(scrapHome)), .notSaved = std::nullopt };
}

std::expected<ObtainedIndex, IndexFault> obtainIndex(const std::filesystem::path& scrapHome,
                                                     const IndexSource& source,
                                                     const Toolchain::ToolchainVersion& scrapVersion)
{
    auto fetched = fetchIndex(scrapHome, source, scrapVersion);
    if (fetched.has_value()) {
        return ObtainedIndex{ .index = std::move(fetched->index), .standIn = std::nullopt };
    }
    if (auto* unavailable = std::get_if<IndexUnavailable>(&fetched.error()); unavailable != nullptr) {
        return fallBackOnCopy(scrapHome, source, scrapVersion, std::move(*unavailable));
    }
    return std::unexpected(std::move(fetched.error()));
}

}  // namespace scrap::Install
