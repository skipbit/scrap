#include "store/UrlStore.h"

#include "archive/Archive.h"
#include "digest/Sha256File.h"
#include "fetch/UrlFetch.h"
#include "file/FileLock.h"
#include "file/WorkDirectory.h"

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace scrap::Store {

namespace {

constexpr std::uint64_t ArchiveSizeLimit = std::uint64_t{ 8 } * 1024 * 1024 * 1024;
constexpr std::uint64_t UnpackedSizeLimit = std::uint64_t{ 32 } * 1024 * 1024 * 1024;

std::filesystem::path urlEntries(const std::filesystem::path& scrapHome)
{
    return scrapHome / "sources" / "url";
}

std::filesystem::path workRoot(const std::filesystem::path& scrapHome)
{
    return scrapHome / "sources" / ".work";
}

std::expected<File::WorkDirectory, UrlStoreError> makeWork(const std::filesystem::path& scrapHome)
{
    const std::filesystem::path root = workRoot(scrapHome);
    auto work = File::WorkDirectory::below(root, "url");
    if (! work.has_value()) {
        return std::unexpected(StoreNotWritable{ .path = std::move(work.error().path), .code = work.error().code });
    }
    return std::move(*work);
}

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

bool isHeld(const std::filesystem::path& entry)
{
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::symlink_status(entry, ec));
}

/**
 * Unpack @p archive in @p work and move what it holds to @p entry.
 */
std::expected<void, UrlStoreError> unpackAt(const UrlStoreRequest& request, const std::filesystem::path& archive, const std::filesystem::path& work, const std::filesystem::path& entry)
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
    std::filesystem::rename(unpacked, entry, ec);
    if (ec) {
        return std::unexpected(StoreNotWritable{ .path = entry, .code = ec });
    }
    return {};
}

/**
 * The places in the store for one run of obtainUrl.
 */
struct Places {
    std::filesystem::path entries;
    std::filesystem::path work;
    std::filesystem::path archive;
};

std::expected<File::FileLock, UrlStoreError> lockEntry(const Places& places, const std::string& sha256)
{
    const std::filesystem::path file = places.entries / (sha256 + ".lock");
    auto lock = File::FileLock::acquire(file);
    if (! lock.has_value()) {
        return std::unexpected(StoreNotWritable{ .path = file, .code = lock.error() });
    }
    return std::move(*lock);
}

/**
 * Take the turn on @p sha256, and use what is held or fetch and place it.
 */
std::expected<StoredUrl, UrlStoreError> obtainKnown(const UrlStoreRequest& request, const Places& places, const std::string& sha256)
{
    const auto lock = lockEntry(places, sha256);
    if (! lock.has_value()) {
        return std::unexpected(lock.error());
    }
    const std::filesystem::path entry = places.entries / sha256;
    if (isHeld(entry)) {
        return StoredUrl{ .directory = entry, .sha256 = sha256 };
    }
    if (auto fetched = fetchChecked(request, places.archive); ! fetched.has_value()) {
        return std::unexpected(std::move(fetched.error()));
    }
    if (auto placed = unpackAt(request, places.archive, places.work, entry); ! placed.has_value()) {
        return std::unexpected(std::move(placed.error()));
    }
    return StoredUrl{ .directory = entry, .sha256 = sha256 };
}

/**
 * Fetch to learn the SHA-256, then take the turn on it and place what was
 * fetched unless another placed it first.
 */
std::expected<StoredUrl, UrlStoreError> obtainUnknown(const UrlStoreRequest& request, const Places& places)
{
    auto sha256 = fetchChecked(request, places.archive);
    if (! sha256.has_value()) {
        return std::unexpected(std::move(sha256.error()));
    }
    const auto lock = lockEntry(places, *sha256);
    if (! lock.has_value()) {
        return std::unexpected(lock.error());
    }
    const std::filesystem::path entry = places.entries / *sha256;
    if (! isHeld(entry)) {
        if (auto placed = unpackAt(request, places.archive, places.work, entry); ! placed.has_value()) {
            return std::unexpected(std::move(placed.error()));
        }
    }
    return StoredUrl{ .directory = entry, .sha256 = std::move(*sha256) };
}

}  // anonymous namespace

std::expected<StoredUrl, UrlStoreError> obtainUrl(const UrlStoreRequest& request)
{
    const std::filesystem::path entries = urlEntries(request.scrapHome);
    File::discardAbandonedWork(workRoot(request.scrapHome), std::filesystem::file_time_type::clock::now());
    // An entry appears whole by a rename and is never rewritten, so one held
    // is used without the lock or a place to work.
    if (request.sha256.has_value() && isHeld(entries / *request.sha256)) {
        return StoredUrl{ .directory = entries / *request.sha256, .sha256 = *request.sha256 };
    }
    std::error_code ec;
    std::filesystem::create_directories(entries, ec);
    if (ec) {
        return std::unexpected(StoreNotWritable{ .path = entries, .code = ec });
    }
    const auto work = makeWork(request.scrapHome);
    if (! work.has_value()) {
        return std::unexpected(work.error());
    }
    const Places places{ .entries = entries, .work = work->path(), .archive = work->path() / "archive" };
    if (request.sha256.has_value()) {
        return obtainKnown(request, places, *request.sha256);
    }
    return obtainUnknown(request, places);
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
