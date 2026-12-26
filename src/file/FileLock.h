#pragma once

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <system_error>

namespace scrap::File {

/**
 * @brief An exclusive lock on a file, held until it is destroyed.
 *
 * The lock is flock(2)'s, so it is held by this open of the file: another
 * process, or another open in this one, waits for it. The file stays when the
 * lock is released, as removing it would let two processes lock two files of
 * one name.
 */
class FileLock {
public:
    /**
     * @brief Lock @p file, creating it when it is missing, and wait while
     *        another holds it.
     *
     * @return The lock, or what the operating system reported.
     */
    [[nodiscard]] static std::expected<FileLock, std::error_code> acquire(const std::filesystem::path& file);

    /**
     * @brief Lock @p file as acquire() does, without waiting.
     *
     * @return The lock, nothing while another holds it, or what the operating
     *         system reported.
     */
    [[nodiscard]] static std::expected<std::optional<FileLock>, std::error_code> tryAcquire(const std::filesystem::path& file);

    FileLock(FileLock&& other) noexcept;
    FileLock& operator=(FileLock&&) = delete;
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock();

    /**
     * @brief Whether @p file is the file this locks.
     *
     * It is another, or none, when the file was removed after it was opened,
     * as may happen while acquire() waits.
     *
     * @return The answer, or why @p file could not be examined.
     */
    [[nodiscard]] std::expected<bool, std::error_code> isOn(const std::filesystem::path& file) const;

private:
    explicit FileLock(int descriptor);

    int _descriptor = -1;
};

}  // namespace scrap::File
