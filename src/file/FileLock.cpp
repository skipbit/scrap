#include "file/FileLock.h"

#include "file/PosixFile.h"

#include <cerrno>
#include <expected>  // IWYU pragma: keep
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace scrap::File {

namespace {

/// The umask narrows it, as it does for what the compiler writes.
constexpr mode_t WritableByEveryone = 0666;

/**
 * Open @p file to lock it, creating it when it is missing.
 */
std::expected<int, std::error_code> openToLock(const std::filesystem::path& file)
{
    const int descriptor = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, WritableByEveryone);
    if (descriptor < 0) {
        return std::unexpected(lastFailure());
    }
    return descriptor;
}

/**
 * Apply @p operation of flock(2) to @p descriptor, again when a signal
 * interrupts it.
 */
std::error_code applyLock(const int descriptor, const int operation)
{
    while (::flock(descriptor, operation) != 0) {
        if (errno != EINTR) {
            return lastFailure();
        }
    }
    return {};
}

}  // anonymous namespace

std::expected<FileLock, std::error_code> FileLock::acquire(const std::filesystem::path& file)
{
    const auto descriptor = openToLock(file);
    if (! descriptor.has_value()) {
        return std::unexpected(descriptor.error());
    }
    FileLock lock{ *descriptor };
    if (const std::error_code failure = applyLock(*descriptor, LOCK_EX); failure) {
        return std::unexpected(failure);
    }
    return lock;
}

std::expected<std::optional<FileLock>, std::error_code> FileLock::tryAcquire(const std::filesystem::path& file)
{
    const auto descriptor = openToLock(file);
    if (! descriptor.has_value()) {
        return std::unexpected(descriptor.error());
    }
    FileLock lock{ *descriptor };
    if (const std::error_code failure = applyLock(*descriptor, LOCK_EX | LOCK_NB); failure) {
        if (failure == std::errc::operation_would_block) {
            return std::nullopt;
        }
        return std::unexpected(failure);
    }
    return lock;
}

FileLock::FileLock(const int descriptor)
    : _descriptor{ descriptor }
{
}

FileLock::FileLock(FileLock&& other) noexcept
    : _descriptor{ std::exchange(other._descriptor, -1) }
{
}

FileLock::~FileLock()
{
    if (_descriptor >= 0) {
        ::close(_descriptor);
    }
}

std::expected<bool, std::error_code> FileLock::isOn(const std::filesystem::path& file) const
{
    struct stat locked { };
    if (::fstat(_descriptor, &locked) != 0) {
        return std::unexpected(lastFailure());
    }
    struct stat found { };
    if (::stat(file.c_str(), &found) != 0) {
        const std::error_code failure = lastFailure();
        if (failure == std::errc::no_such_file_or_directory) {
            return false;
        }
        return std::unexpected(failure);
    }
    return (locked.st_dev == found.st_dev) && (locked.st_ino == found.st_ino);
}

}  // namespace scrap::File
