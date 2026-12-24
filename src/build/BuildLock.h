#pragma once

#include "file/FileLock.h"

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>
#include <system_error>

namespace scrap::Build {

/// The file a command that writes to a build directory locks, in that directory.
inline constexpr std::string_view LockFileName = ".scrap-lock";

/**
 * @brief The step at which locking a build directory failed.
 */
enum class BuildLockStep : std::uint8_t {
    CreateDirectory,  ///< The build directory could not be created.
    LockFile          ///< The file in it could not be created or locked.
};

/**
 * @brief A build directory could not be locked.
 */
struct BuildLockFailure {
    BuildLockStep step = BuildLockStep::LockFile;
    std::filesystem::path path;  ///< The directory or the file, whichever the step names.
    std::error_code code;        ///< What the operating system reported.
};

/**
 * @brief Keep every other command that locks @p directory out of it until
 *        the lock is destroyed.
 *
 * The directory is created when it is missing, also when another command
 * removed it while this waited.
 *
 * @param directory The build directory of a profile, absolute.
 * @param onWait Called once, before waiting, when another command holds the lock.
 * @return The lock, nothing on a file system that has no locks, or why the
 *         directory could not be locked.
 */
[[nodiscard]] std::expected<std::optional<File::FileLock>, BuildLockFailure> lockBuildDirectory(const std::filesystem::path& directory,
                                                                                                const std::function<void()>& onWait);

}  // namespace scrap::Build
