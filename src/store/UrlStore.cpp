#include "store/UrlStore.h"

#include "archive/Archive.h"
#include "digest/Sha256File.h"
#include "fetch/UrlFetch.h"
#include "store/SourceEntries.h"

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace scrap::Store {

namespace {

constexpr std::uint64_t ArchiveSizeLimit = std::uint64_t{ 8 } * 1024 * 1024 * 1024;
constexpr std::uint64_t UnpackedSizeLimit = std::uint64_t{ 32 } * 1024 * 1024 * 1024;

/**
 * Fetch the archive to @p archive and learn its SHA-256, checking it against
 * the one asked for.
 */
std::expected<std::string, UrlStoreError> fetchChecked(const UrlStoreRequest& request, const std::filesystem::path& archive)
{
    auto fetched = Fetch::fetchToFile({ .url = request.url, .destination = archive, .certificateBundle = request.certificateBundle, .sizeLimit = ArchiveSizeLimit, .headers = {} });
    if (! fetched.has_value()) {
        return std::unexpected(UrlNotFetched{ .error = std::move(fetched.error()) });
    }
    auto digest = Digest::sha256OfFile(archive);
    if (! digest.has_value()) {
        return std::unexpected(StoreNotWritable{ .path = archive, .code = digest.error() });
    }
    if (request.sha256.has_value() && (*digest != *request.sha256)) {
        return std::unexpected(UrlHashMismatch{ .url = request.url, .expected = *request.sha256, .actual = std::move(*digest) });
    }
    return std::move(*digest);
}

/**
 * Unpack @p archive in @p work and place what it holds as the entry of
 * @p sha256.
 */
std::expected<void, UrlStoreError> unpackAt(const UrlStoreRequest& request, const std::filesystem::path& archive, const std::filesystem::path& work, const SourceEntries& entries, const std::string& sha256)
{
    const std::filesystem::path unpacked = work / "unpacked";
    std::error_code ec;
    std::filesystem::create_directory(unpacked, ec);
    if (ec) {
        return std::unexpected(StoreNotWritable{ .path = unpacked, .code = ec });
    }
    if (auto done = Archive::unpack(archive, unpacked, UnpackedSizeLimit); ! done.has_value()) {
        return std::unexpected(UrlNotUnpacked{ .url = request.url, .failure = std::move(done.error()) });
    }
    if (auto placed = entries.place(unpacked, sha256); ! placed.has_value()) {
        return std::unexpected(std::move(placed.error()));
    }
    return {};
}

/**
 * Take the turn on @p sha256, and use what is held or fetch and place it.
 */
std::expected<StoredUrl, UrlStoreError> obtainKnown(const UrlStoreRequest& request, const SourceEntries& entries, const std::filesystem::path& work, const std::string& sha256)
{
    const auto lock = entries.lock(sha256);
    if (! lock.has_value()) {
        return std::unexpected(lock.error());
    }
    if (! entries.holds(sha256)) {
        const std::filesystem::path archive = work / "archive";
        if (auto fetched = fetchChecked(request, archive); ! fetched.has_value()) {
            return std::unexpected(std::move(fetched.error()));
        }
        if (auto placed = unpackAt(request, archive, work, entries, sha256); ! placed.has_value()) {
            return std::unexpected(std::move(placed.error()));
        }
    }
    return StoredUrl{ .directory = entries.entry(sha256), .sha256 = sha256 };
}

/**
 * Fetch to learn the SHA-256, then take the turn on it and place what was
 * fetched unless another placed it first.
 */
std::expected<StoredUrl, UrlStoreError> obtainUnknown(const UrlStoreRequest& request, const SourceEntries& entries, const std::filesystem::path& work)
{
    const std::filesystem::path archive = work / "archive";
    auto sha256 = fetchChecked(request, archive);
    if (! sha256.has_value()) {
        return std::unexpected(std::move(sha256.error()));
    }
    const auto lock = entries.lock(*sha256);
    if (! lock.has_value()) {
        return std::unexpected(lock.error());
    }
    if (! entries.holds(*sha256)) {
        if (auto placed = unpackAt(request, archive, work, entries, *sha256); ! placed.has_value()) {
            return std::unexpected(std::move(placed.error()));
        }
    }
    return StoredUrl{ .directory = entries.entry(*sha256), .sha256 = std::move(*sha256) };
}

}  // anonymous namespace

std::optional<StoredUrl> heldUrl(const std::filesystem::path& scrapHome, const std::string& sha256)
{
    const SourceEntries entries{ scrapHome, "url" };
    return entries.holds(sha256) ? std::optional{ StoredUrl{ .directory = entries.entry(sha256), .sha256 = sha256 } } : std::nullopt;
}

std::expected<StoredUrl, UrlStoreError> obtainUrl(const UrlStoreRequest& request)
{
    const SourceEntries entries{ request.scrapHome, "url" };
    entries.discardAbandonedWork();
    if (request.sha256.has_value() && entries.holds(*request.sha256)) {
        return StoredUrl{ .directory = entries.entry(*request.sha256), .sha256 = *request.sha256 };
    }
    const auto work = entries.makeWork();
    if (! work.has_value()) {
        return std::unexpected(work.error());
    }
    if (request.sha256.has_value()) {
        return obtainKnown(request, entries, work->path(), *request.sha256);
    }
    return obtainUnknown(request, entries, work->path());
}

std::filesystem::path dependencyRoot(const std::filesystem::path& directory)
{
    std::error_code ec;
    std::filesystem::directory_iterator it(directory, ec);
    if (ec || (it == std::filesystem::directory_iterator{})) {
        return directory;
    }
    const std::filesystem::directory_entry only = *it;
    if (it.increment(ec); ec || (it != std::filesystem::directory_iterator{})) {
        return directory;
    }
    if (! only.is_directory(ec) || only.is_symlink(ec)) {
        return directory;
    }
    return only.path();
}

}  // namespace scrap::Store
