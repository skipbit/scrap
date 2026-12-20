#include "command/ManifestChange.h"

#include "command/DependencyOptions.h"
#include "command/DependencyResolution.h"
#include "command/WriteFailureHint.h"
#include "file/StagedFile.h"
#include "file/WholeFile.h"
#include "project/ProjectLoader.h"
#include "project/ProjectLocator.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>

namespace scrap::Command {

namespace {

/**
 * Report on standard error that scrap.toml could not be written, for @p code.
 */
void reportWriteFailure(const std::string_view attempt, const std::error_code& code)
{
    std::cerr << "error: cannot " << attempt << " " << Project::ManifestFileName << ": " << code.message() << '\n'
              << sharedWriteHint(code).value_or("hint: check that the project directory can be written\n");
}

/**
 * Put @p text at @p file, which exists, through any symbolic link and with the
 * permissions it has.
 */
std::error_code rewriteFile(const std::filesystem::path& file, const std::string_view text)
{
    std::error_code ec;
    const std::filesystem::path target = std::filesystem::canonical(file, ec);
    if (ec) {
        return ec;
    }
    const std::filesystem::perms permissions = std::filesystem::status(target, ec).permissions();
    if (ec) {
        return ec;
    }
    auto staged = File::StagedFile::begin(target);
    if (! staged.has_value()) {
        return staged.error();
    }
    if (const std::error_code failure = staged->setPermissions(permissions)) {
        return failure;
    }
    if (const std::error_code failure = staged->append(text)) {
        return failure;
    }
    return staged->commit();
}

}  // anonymous namespace

std::expected<std::string, int> readManifestText(const Project::LoadedProject& project)
{
    auto text = File::readWholeFile(project.root / Project::ManifestFileName);
    if (! text.has_value()) {
        std::cerr << "error: cannot read " << Project::ManifestFileName << "\nhint: check that it is a readable file\n";
        return std::unexpected(1);
    }
    return *text;
}

std::expected<void, int> writeChange(const Project::LoadedProject& project, const ManifestChange& change)
{
    const auto now = readManifestText(project);
    if (! now.has_value()) {
        return std::unexpected(now.error());
    }
    if (*now != change.textBefore) {
        std::cerr << "error: cannot write " << Project::ManifestFileName << ": it has changed since this command read it\nhint: run the command again\n";
        return std::unexpected(1);
    }
    const std::filesystem::path file = project.root / Project::ManifestFileName;
    if (const std::error_code written = rewriteFile(file, change.text); written) {
        reportWriteFailure("write", written);
        return std::unexpected(1);
    }
    const auto written = writeLockfile(project, change.lockfileBefore, change.lockfile, DependencyOptions{});
    if (! written.has_value()) {
        if (const std::error_code restored = rewriteFile(file, change.textBefore); restored) {
            reportWriteFailure("restore", restored);
        }
    }
    return written;
}

}  // namespace scrap::Command
