#pragma once

#include "file/FileLock.h"
#include "file/WorkDirectory.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace scrap::Store {

/**
 * @brief Something in the store could not be made, read or moved.
 */
struct StoreNotWritable {
    std::filesystem::path path;
    std::error_code code;
};

/**
 * @brief The sources of one kind in the store below the scrap home.
 *
 * Each is a directory named after a key that stands for its content. It
 * appears whole by a rename and is never rewritten, so one held is used
 * without the lock on it.
 */
class SourceEntries {
public:
    /**
     * @param kind The name of the kind, "url" or "git".
     */
    SourceEntries(const std::filesystem::path& scrapHome, std::string_view kind);

    /**
     * @brief Where the source named @p key is, or would be.
     */
    [[nodiscard]] std::filesystem::path entry(const std::string& key) const;

    /**
     * @brief Whether the source named @p key is in the store.
     */
    [[nodiscard]] bool holds(const std::string& key) const;

    /**
     * @brief Wait for the turn to place the source named @p key.
     */
    [[nodiscard]] std::expected<File::FileLock, StoreNotWritable> lock(const std::string& key) const;

    /**
     * @brief Move @p directory, which is in a work directory of the store,
     *        in place as the source named @p key.
     */
    [[nodiscard]] std::expected<void, StoreNotWritable> place(const std::filesystem::path& directory, const std::string& key) const;

    /**
     * @brief A directory of its own for one run, on the file system of the
     *        entries.
     */
    [[nodiscard]] std::expected<File::WorkDirectory, StoreNotWritable> makeWork() const;

    /**
     * @brief Remove what runs that stopped a day ago or earlier left behind.
     */
    void discardAbandonedWork() const;

private:
    std::string _kind;
    std::filesystem::path _entries;
    std::filesystem::path _work;
};

}  // namespace scrap::Store
