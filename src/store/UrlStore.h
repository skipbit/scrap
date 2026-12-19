#pragma once

#include "archive/Archive.h"
#include "fetch/UrlFetch.h"
#include "store/SourceEntries.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <variant>

namespace scrap::Store {

/**
 * @brief What to obtain, and what fetching it may use.
 */
struct UrlStoreRequest {
    std::filesystem::path scrapHome;
    std::string url;
    /// The SHA-256 the archive must have, in lowercase hexadecimal, when it is known.
    std::optional<std::string> sha256;
    /// As in Fetch::FetchRequest.
    std::optional<std::filesystem::path> certificateBundle;
};

/**
 * @brief An archive unpacked in the store.
 */
struct StoredUrl {
    std::filesystem::path directory;  ///< What the archive holds, never written to again.
    std::string sha256;               ///< Of the archive, in lowercase hexadecimal.
};

/**
 * @brief The archive could not be fetched.
 */
struct UrlNotFetched {
    Fetch::FetchError error;
};

/**
 * @brief The archive fetched is not the one asked for.
 */
struct UrlHashMismatch {
    std::string url;
    std::string expected;
    std::string actual;
};

/**
 * @brief The archive fetched could not be unpacked.
 */
struct UrlNotUnpacked {
    std::string url;
    Archive::NotUnpacked failure;
};

using UrlStoreError = std::variant<UrlNotFetched, UrlHashMismatch, UrlNotUnpacked, StoreNotWritable>;

/**
 * @brief The archive whose SHA-256 is @p sha256 in the store below
 *        @p scrapHome, or nothing when the store does not hold it.
 */
[[nodiscard]] std::optional<StoredUrl> heldUrl(const std::filesystem::path& scrapHome, const std::string& sha256);

/**
 * @brief The archive at a URL, unpacked in the store below the scrap home,
 *        fetched only when the store does not hold it yet.
 *
 * The store keeps each archive by its SHA-256 and shares it among projects.
 * When the hash is known, an archive already held is used without fetching;
 * otherwise the archive is fetched to learn it. Processes that obtain the
 * same archive at once take turns, and one finds what the other placed.
 *
 * @return Where it is unpacked, or what went wrong.
 */
[[nodiscard]] std::expected<StoredUrl, UrlStoreError> obtainUrl(const UrlStoreRequest& request);

/**
 * @brief The root of a dependency unpacked at @p directory: the directory
 *        it holds when it holds nothing else, or @p directory itself.
 */
[[nodiscard]] std::filesystem::path dependencyRoot(const std::filesystem::path& directory);

}  // namespace scrap::Store
