#include "build/BuildLock.h"

#include "build/BuildOutput.h"
#include "compile/BuildProfile.h"
#include "file/FileLock.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <functional>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Build {

namespace {

/**
 * Whether @p code tells that the file system has no locks.
 */
bool saysLocksAreMissing(const std::error_code& code)
{
    return (code == std::errc::operation_not_supported) || (code == std::errc::function_not_supported) || (code == std::errc::no_lock_available);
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

std::expected<std::optional<File::FileLock>, BuildLockFailure> lockBuildDirectory(const std::filesystem::path& directory,
                                                                                  const std::function<void()>& onWait)
{
    const std::filesystem::path file = directory / LockFileName;
    bool told = false;
    const auto tellOnce = [&] {
        if (! std::exchange(told, true)) {
            onWait();
        }
    };
    while (true) {
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        if (ec) {
            return std::unexpected(BuildLockFailure{ .step = BuildLockStep::CreateDirectory, .path = directory, .code = ec });
        }
        auto lock = lockOrWait(file, tellOnce);
        if (lock.has_value()) {
            // A command that removed the directory removed the file this
            // locked with it, and the next command locks a new one.
            if (lock->isOn(file)) {
                return std::move(*lock);
            }
            continue;
        }
        if (saysLocksAreMissing(lock.error())) {
            return std::nullopt;
        }
        const bool removedMeanwhile = (lock.error() == std::errc::no_such_file_or_directory) && ! std::filesystem::exists(directory, ec);
        if (! removedMeanwhile) {
            return std::unexpected(BuildLockFailure{ .step = BuildLockStep::LockFile, .path = file, .code = lock.error() });
        }
    }
}

std::vector<File::FileLock> lockEveryBuildDirectory(const std::filesystem::path& projectRoot,
                                                    const std::function<void(const std::filesystem::path&)>& onWait)
{
    std::error_code ec;
    const auto output = std::filesystem::symlink_status(projectRoot / OutputDirectory, ec);
    const bool isLink = std::filesystem::is_symlink(output);
    std::vector<File::FileLock> locks;
    if (! isLink && ! std::filesystem::is_directory(output)) {
        return locks;
    }
    for (const Compile::BuildProfile profile : { Compile::BuildProfile::Debug, Compile::BuildProfile::Release }) {
        const std::filesystem::path directory{ Compile::buildDirectoryOf(profile) };
        if (isLink && ! std::filesystem::exists(projectRoot / directory / LockFileName, ec)) {
            continue;
        }
        auto lock = lockBuildDirectory(projectRoot / directory, [&] {
            onWait(directory);
        });
        if (! lock.has_value()) {
            continue;
        }
        if (std::optional<File::FileLock>& taken = *lock; taken.has_value()) {
            locks.push_back(std::move(*taken));
        }
    }
    return locks;
}

}  // namespace scrap::Build
