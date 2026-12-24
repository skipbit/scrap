#include "build/BuildOutput.h"

#include "build/BuildLock.h"
#include "compile/BuildProfile.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <functional>
#include <ranges>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Build {

namespace {

/**
 * Whether @p directory lies inside the build output directory.
 */
constexpr bool liesInsideOutput(const std::string_view directory)
{
    return directory.starts_with(OutputDirectory) && (directory.size() > OutputDirectory.size()) && (directory[OutputDirectory.size()] == '/');
}

/**
 * What @p directory holds.
 */
std::expected<std::vector<std::filesystem::path>, std::error_code> entriesOf(const std::filesystem::path& directory)
{
    std::vector<std::filesystem::path> entries;
    std::error_code ec;
    for (std::filesystem::directory_iterator entry{ directory, ec }; (! ec) && (entry != std::filesystem::directory_iterator{}); entry.increment(ec)) {
        entries.push_back(entry->path());
    }
    if (ec) {
        return std::unexpected(ec);
    }
    return entries;
}

/**
 * Remove @p directory unless something was put in it meanwhile.
 */
std::error_code removeEmptied(const std::filesystem::path& directory)
{
    std::error_code ec;
    std::filesystem::remove(directory, ec);
    return (ec == std::errc::directory_not_empty) ? std::error_code{} : ec;
}

/**
 * Remove @p directory, the build directory of a profile, its lock file last.
 */
std::error_code removeBuildDirectory(const std::filesystem::path& directory)
{
    const auto entries = entriesOf(directory);
    if (! entries.has_value()) {
        return entries.error();
    }
    std::error_code ec;
    for (const std::filesystem::path& entry : *entries) {
        if (entry.filename() == LockFileName) {
            continue;
        }
        std::filesystem::remove_all(entry, ec);
        if (ec) {
            return ec;
        }
    }
    std::filesystem::remove(directory / LockFileName, ec);
    return ec ? ec : removeEmptied(directory);
}

/**
 * Whether @p entry is a directory, not a link to one, with a lock file.
 */
bool isLockedDirectory(const std::filesystem::path& entry)
{
    std::error_code ignored;
    return std::filesystem::is_directory(std::filesystem::symlink_status(entry, ignored)) && std::filesystem::is_regular_file(entry / LockFileName, ignored);
}

/**
 * Remove @p directory, which holds the output of every build. The locked
 * directories go last, so a build waits while the rest is removed.
 */
std::error_code removeOutputDirectory(const std::filesystem::path& directory)
{
    auto entries = entriesOf(directory);
    if (! entries.has_value()) {
        return entries.error();
    }
    const auto locked = std::ranges::partition(*entries, std::not_fn(isLockedDirectory));
    std::error_code ec;
    for (const std::filesystem::path& entry : std::ranges::subrange(entries->begin(), locked.begin())) {
        std::filesystem::remove_all(entry, ec);
        if (ec) {
            return ec;
        }
    }
    for (const std::filesystem::path& entry : locked) {
        ec = removeBuildDirectory(entry);
        if (ec) {
            return ec;
        }
    }
    return removeEmptied(directory);
}

}  // anonymous namespace

// clean removes what build writes only while the one lies inside the other.
static_assert(std::ranges::all_of(Compile::AllBuildProfiles,
                                  [](const Compile::BuildProfile profile) {
                                      return liesInsideOutput(Compile::buildDirectoryOf(profile));
                                  }),
              "every build directory must lie inside the build output directory");

std::expected<OutputRemoval, OutputRemovalFailure> removeOutput(const std::filesystem::path& directory)
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(directory, ec);
    if (status.type() == std::filesystem::file_type::not_found) {
        return OutputRemoval::NothingThere;
    }
    if (ec) {
        return std::unexpected{ OutputRemovalFailure{ .problem = OutputRemovalProblem::CannotInspect, .path = directory, .code = ec } };
    }

    switch (status.type()) {
    case std::filesystem::file_type::directory:
        ec = removeOutputDirectory(directory);
        break;
    case std::filesystem::file_type::symlink:
        std::filesystem::remove(directory, ec);
        break;
    default:
        return std::unexpected{ OutputRemovalFailure{ .problem = OutputRemovalProblem::NotADirectory, .path = directory, .code = {} } };
    }
    if (ec) {
        return std::unexpected{ OutputRemovalFailure{ .problem = OutputRemovalProblem::CannotRemove, .path = directory, .code = ec } };
    }
    return OutputRemoval::Removed;
}

std::vector<BuildDirectoryLock> lockEveryBuildDirectory(const std::filesystem::path& projectRoot,
                                                        const std::function<void(const std::filesystem::path&)>& onWait)
{
    std::error_code ec;
    const auto output = std::filesystem::symlink_status(projectRoot / OutputDirectory, ec);
    const bool isLink = std::filesystem::is_symlink(output);
    std::vector<BuildDirectoryLock> locks;
    if (! isLink && ! std::filesystem::is_directory(output)) {
        return locks;
    }
    for (const Compile::BuildProfile profile : Compile::AllBuildProfiles) {
        const std::filesystem::path directory{ Compile::buildDirectoryOf(profile) };
        if (isLink && ! std::filesystem::exists(projectRoot / directory / LockFileName, ec)) {
            continue;
        }
        auto lock = lockBuildDirectory(projectRoot / directory, [&] {
            onWait(directory);
        });
        if (lock.has_value()) {
            locks.push_back(std::move(*lock));
        }
    }
    return locks;
}

}  // namespace scrap::Build
