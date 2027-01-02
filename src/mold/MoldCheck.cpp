#include "mold/MoldCheck.h"

#include "file/WholeFile.h"
#include "mold/ChannelDirectory.h"
#include "mold/Mold.h"
#include "mold/MoldParser.h"
#include "project/ManifestError.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace scrap::Mold {

namespace {

using Project::ManifestError;
using Project::ManifestErrorKind;
using Project::SourcePosition;

/// How the molds of a channel are laid out, as a message names it.
constexpr const char* Layout = "<name>/<version>/mold.toml";

/**
 * An error about @p file as a whole.
 */
ManifestError wholeFileError(const std::filesystem::path& file, std::string message, const ManifestErrorKind kind)
{
    return ManifestError{ .file = file, .position = std::nullopt, .key = {}, .message = std::move(message), .kind = kind };
}

/**
 * The result when @p message keeps any mold at @p path from being checked.
 */
MoldCheckResult nothingChecked(const std::filesystem::path& path, std::string message, const ManifestErrorKind kind)
{
    return MoldCheckResult{ .checked = 0, .errors = { wholeFileError(path, std::move(message), kind) } };
}

/**
 * Add to @p errors where the name and the version in @p parsed, read from
 * @p file, are not those of the directories the file is in. What could not be
 * read has an error already.
 */
void reportMisplaced(const std::filesystem::path& file, const ParsedMold& parsed, std::vector<ManifestError>& errors)
{
    const auto report = [&](const std::string& key, const SourcePosition position, const std::string& expected, const std::filesystem::path& directory) {
        if (directory.filename() != expected) {
            errors.push_back(ManifestError{ .file = file,
                                            .position = position,
                                            .key = key,
                                            .message = "belongs in the directory '" + expected + "', not '" + directory.filename().string() + "'",
                                            .kind = ManifestErrorKind::Invalid });
        }
    };
    const std::filesystem::path version = file.parent_path();
    if (! parsed.mold.name.empty()) {
        report("name", parsed.positions.name, parsed.mold.name, version.parent_path());
    }
    if (! parsed.mold.version.empty()) {
        report("version", parsed.positions.version, versionDirectoryName(parsed.mold), version);
    }
}

/**
 * Add to @p errors the dependencies of @p parsed, read from @p file, that
 * the channel in @p channel does not have.
 */
void reportDependenciesOutside(const std::filesystem::path& file,
                               const ParsedMold& parsed,
                               const std::filesystem::path& channel,
                               std::vector<ManifestError>& errors)
{
    for (const MoldDependency& dependency : parsed.mold.dependencies) {
        if (! hasPackage(channel, dependency.name)) {
            errors.push_back(ManifestError{ .file = file,
                                            .position = parsed.positions.dependencies.at(dependency.name),
                                            .key = "dependencies." + dependency.name,
                                            .message = "the channel has no mold of '" + dependency.name + "'; a mold depends only on packages of its own channel",
                                            .kind = ManifestErrorKind::Invalid });
        }
    }
}

/**
 * What is wrong with the mold in @p file, in the order of its lines.
 */
std::vector<ManifestError> errorsIn(const std::filesystem::path& file)
{
    const auto text = File::readWholeFile(file);
    if (! text.has_value()) {
        return { wholeFileError(file, (text.error() == File::ReadFailure::CannotOpen) ? "cannot open the mold" : "cannot read the mold", ManifestErrorKind::Unreadable) };
    }
    ParsedMold parsed = parseMold(*text, file);
    std::vector<ManifestError> errors = std::move(parsed.errors);
    reportMisplaced(file, parsed, errors);
    reportDependenciesOutside(file, parsed, file.parent_path().parent_path().parent_path(), errors);
    std::ranges::stable_sort(errors, {}, [](const ManifestError& error) {
        const SourcePosition position = error.position.value_or(SourcePosition{});
        return std::tuple{ position.line, position.column };
    });
    return errors;
}

}  // anonymous namespace

MoldCheckResult checkMold(const std::filesystem::path& file)
{
    if (file.filename() == MoldFileName) {
        return MoldCheckResult{ .checked = 1, .errors = errorsIn(file) };
    }
    std::error_code ec;
    if (! std::filesystem::exists(file, ec)) {
        return nothingChecked(file, "does not exist", ManifestErrorKind::Unreadable);
    }
    return nothingChecked(file, std::string{ "is not a mold; the molds of a channel are at " } + Layout, ManifestErrorKind::Invalid);
}

MoldCheckResult checkChannel(const std::filesystem::path& directory)
{
    const auto files = moldFilesIn(directory);
    if (! files.has_value()) {
        return nothingChecked(files.error().path, "cannot read the directory: " + files.error().code.message(), ManifestErrorKind::Unreadable);
    }
    if (files->empty()) {
        return nothingChecked(directory, std::string{ "has no molds; the molds of a channel are at " } + Layout, ManifestErrorKind::Invalid);
    }
    MoldCheckResult result{ .checked = files->size(), .errors = {} };
    for (const std::filesystem::path& file : *files) {
        std::ranges::move(errorsIn(file), std::back_inserter(result.errors));
    }
    return result;
}

}  // namespace scrap::Mold
