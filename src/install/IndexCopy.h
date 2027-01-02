#pragma once

#include "fetch/UrlFetch.h"
#include "toolchain/ToolchainIndex.h"
#include "toolchain/ToolchainVersion.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <variant>

namespace scrap::Install {

/**
 * @brief Where an index is served. A copy fetched from either URL is a copy
 *        of it.
 */
struct IndexLocation {
    std::string url;
    std::optional<std::string> formerUrl = std::nullopt;  ///< Where it was served before, when it has moved.
};

/**
 * @brief Where the index comes from.
 */
struct IndexSource {
    IndexLocation location;
    std::optional<std::filesystem::path> certificateBundle;
};

/**
 * @brief The saved copy in use, in place of an index that could not be had.
 */
struct CopyStandingIn {
    std::optional<std::string> fetchedAt;  ///< When it was fetched, in UTC. Nothing when unknown.
    std::string reason;                    ///< Why the index could not be had.
};

/**
 * @brief The index to choose from.
 */
struct ObtainedIndex {
    Toolchain::ToolchainIndex index;
    std::optional<CopyStandingIn> standIn;  ///< Nothing when the index is fresh.
};

/**
 * @brief No index could be fetched, and no saved copy can stand in.
 */
struct IndexUnavailable {
    std::string reason;
    std::optional<Fetch::FetchError> fetchError;  ///< The failure of the transfer, when it was one.
};

/**
 * @brief The index declares a format this scrap does not read.
 */
struct IndexFormatUnsupported {
    std::string format;
};

using IndexFault = std::variant<IndexUnavailable, IndexFormatUnsupported>;

/**
 * @brief The index fetched could not be saved where @p file is.
 */
struct IndexNotSaved {
    std::filesystem::path file;
    std::error_code code;
};

/**
 * @brief The index just fetched.
 */
struct FetchedIndex {
    Toolchain::ToolchainIndex index;
    std::optional<std::string> fetchedAt;   ///< When it was fetched, in UTC, as the saved copy will tell it. Nothing when it cannot be told.
    std::optional<IndexNotSaved> notSaved;  ///< Why it was not saved, when it was not.
};

/**
 * @brief The copy of the index saved when it was last fetched.
 */
struct SavedIndex {
    Toolchain::ToolchainIndex index;
    std::optional<std::string> fetchedAt;  ///< When it was fetched, in UTC. Nothing when unknown.
};

/**
 * @brief Read the copy of the index at @p location saved below @p scrapHome,
 *        without fetching anything.
 *
 * @return The copy; nothing when none is saved, when it is one of another
 *         index or nothing says where it came from, or when it cannot be
 *         read; or the format it declares when this scrap does not read it.
 */
[[nodiscard]] std::expected<std::optional<SavedIndex>, IndexFormatUnsupported> readSavedIndex(const std::filesystem::path& scrapHome,
                                                                                              const IndexLocation& location,
                                                                                              const Toolchain::ToolchainVersion& scrapVersion);

/**
 * @brief Fetch the index and save it below @p scrapHome, without falling back
 *        on the copy saved before.
 *
 * What was fetched replaces the saved copy only once it has been read in full,
 * so a transfer cut short or an index its maker got wrong leaves the previous
 * copy as it was. The copy is saved with its URL, and the time it was last
 * written tells when it was fetched.
 *
 * @return The index, when it was fetched and whether it was saved, or why it
 *         could not be had.
 */
[[nodiscard]] std::expected<FetchedIndex, IndexFault> fetchIndex(const std::filesystem::path& scrapHome,
                                                                 const IndexSource& source,
                                                                 const Toolchain::ToolchainVersion& scrapVersion);

/**
 * @brief Fetch the index and save it below @p scrapHome, or fall back on the
 *        copy saved before.
 *
 * What was fetched replaces the saved copy only once it has been read in full,
 * so a transfer cut short or an index its maker got wrong leaves the previous
 * copy as it was. An index in a format this scrap does not read is not passed
 * over, since an older copy would hide that scrap needs updating. Only a copy
 * of the same index stands in, so one never answers for another.
 * The copy is saved with its URL.
 *
 * @return The index, or why there is none.
 */
[[nodiscard]] std::expected<ObtainedIndex, IndexFault> obtainIndex(const std::filesystem::path& scrapHome,
                                                                   const IndexSource& source,
                                                                   const Toolchain::ToolchainVersion& scrapVersion);

}  // namespace scrap::Install
