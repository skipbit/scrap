#include "build/BuildLock.h"

#include "file/FileLock.h"

#include <chrono>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <functional>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

namespace scrap::Build {

namespace {

/// How often a directory that keeps being removed is made anew. A file system
/// that numbers its files differently each time never shows the locked file
/// as the current one, and the last lock is taken as it is.
constexpr int MostAttempts = 100;

/// How long a removal under way is given to end before the next attempt.
constexpr std::chrono::milliseconds AttemptInterval{ 1 };

/**
 * Whether @p code tells that the file system has no locks.
 */
bool saysLocksAreMissing(const std::error_code& code)
{
    // macOS tells the first two apart.
    return (code == std::errc::operation_not_supported) || (code == std::errc::not_supported) || (code == std::errc::function_not_supported) || (code == std::errc::no_lock_available);
}

/**
 * Whether @p code tells that the directory above was removed meanwhile.
 */
bool saysParentWasRemoved(const std::error_code& code)
{
    // macOS tells the second while the removal is under way.
    return (code == std::errc::no_such_file_or_directory) || (code == std::errc::invalid_argument);
}

/**
 * Lock @p file, calling @p onWait before waiting for another that holds it.
 */
std::expected<File::FileLock, std::error_code> lockOrWait(const std::filesystem::path& file, const std::function<void()>& onWait)
{
    auto lock = File::FileLock::tryAcquire(file);
    if (! lock.has_value()) {
        return std::unexpected(lock.error());
    }
    if (std::optional<File::FileLock>& taken = *lock; taken.has_value()) {
        return std::move(*taken);
    }
    onWait();
    return File::FileLock::acquire(file);
}

}  // anonymous namespace

std::expected<BuildDirectoryLock, BuildLockFailure> lockBuildDirectory(const std::filesystem::path& directory,
                                                                       const std::function<void()>& onWait)
{
    const std::filesystem::path file = directory / LockFileName;
    bool told = false;
    const auto tellOnce = [&] {
        if (! std::exchange(told, true)) {
            onWait();
        }
    };
    for (int attempt = 1;; ++attempt) {
        if (attempt > 1) {
            std::this_thread::sleep_for(AttemptInterval);
        }
        const bool mayRetry = attempt < MostAttempts;
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        if (ec) {
            // A clean may remove the parent while this creates the directory.
            if (mayRetry && saysParentWasRemoved(ec)) {
                continue;
            }
            return std::unexpected(BuildLockFailure{ .step = BuildLockStep::CreateDirectory, .path = directory, .code = ec });
        }
        auto lock = lockOrWait(file, tellOnce);
        if (! lock.has_value()) {
            if (saysLocksAreMissing(lock.error())) {
                return BuildDirectoryLock{ std::nullopt };
            }
            if (mayRetry && saysParentWasRemoved(lock.error())) {
                continue;
            }
            return std::unexpected(BuildLockFailure{ .step = BuildLockStep::LockFile, .path = file, .code = lock.error() });
        }
        // A command that removed the directory removed the file this locked
        // with it, and the next command locks a new one.
        const auto isCurrent = lock->isOn(file);
        if (! isCurrent.has_value()) {
            return std::unexpected(BuildLockFailure{ .step = BuildLockStep::LockFile, .path = file, .code = isCurrent.error() });
        }
        if (*isCurrent || ! mayRetry) {
            return BuildDirectoryLock{ std::move(*lock) };
        }
    }
}

}  // namespace scrap::Build
