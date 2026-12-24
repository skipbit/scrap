#include "build/BuildOutput.h"

#include "build/BuildLock.h"
#include "compile/BuildProfile.h"

#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>

namespace scrap::Build {

namespace {

/**
 * Whether @p directory lies inside the build output directory.
 */
consteval bool liesInsideOutput(const std::string_view directory)
{
    return directory.starts_with(OutputDirectory) && (directory.size() > OutputDirectory.size()) && (directory[OutputDirectory.size()] == '/');
}

/**
 * What @p directory holds.
 */
std::vector<std::filesystem::path> entriesOf(const std::filesystem::path& directory, std::error_code& ec)
{
    std::vector<std::filesystem::path> entries;
    for (std::filesystem::directory_iterator entry{ directory, ec }; (! ec) && (entry != std::filesystem::directory_iterator{}); entry.increment(ec)) {
        entries.push_back(entry->path());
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
    std::error_code ec;
    for (const std::filesystem::path& entry : entriesOf(directory, ec)) {
        if (entry.filename() == LockFileName) {
            continue;
        }
        std::filesystem::remove_all(entry, ec);
        if (ec) {
            return ec;
        }
    }
    if (ec) {
        return ec;
    }
    std::filesystem::remove(directory / LockFileName, ec);
    return ec ? ec : removeEmptied(directory);
}

/**
 * Remove @p directory, which holds the output of every build.
 */
std::error_code removeOutputDirectory(const std::filesystem::path& directory)
{
    std::error_code ec;
    for (const std::filesystem::path& entry : entriesOf(directory, ec)) {
        std::error_code ignored;
        const bool isLocked = std::filesystem::is_directory(std::filesystem::symlink_status(entry, ignored)) && std::filesystem::is_regular_file(entry / LockFileName, ignored);
        if (isLocked) {
            ec = removeBuildDirectory(entry);
        } else {
            std::filesystem::remove_all(entry, ec);
        }
        if (ec) {
            return ec;
        }
    }
    return ec ? ec : removeEmptied(directory);
}

}  // anonymous namespace

// clean removes what build writes only while the one lies inside the other.
static_assert(liesInsideOutput(Compile::buildDirectoryOf(Compile::BuildProfile::Debug)),
              "the debug build directory must lie inside the build output directory");
static_assert(liesInsideOutput(Compile::buildDirectoryOf(Compile::BuildProfile::Release)),
              "the release build directory must lie inside the build output directory");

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

}  // namespace scrap::Build
