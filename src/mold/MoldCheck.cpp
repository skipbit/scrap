#include "mold/MoldCheck.h"

#include "file/WholeFile.h"
#include "mold/ChannelDirectory.h"
#include "mold/Mold.h"
#include "mold/MoldParser.h"
#include "project/ManifestError.h"
#include "project/ManifestFields.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iterator>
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

/**
 * The result when @p message keeps any mold at @p path from being checked.
 */
MoldCheckResult nothingChecked(const std::filesystem::path& path, std::string message, const ManifestErrorKind kind)
{
    return MoldCheckResult{ .checked = 0, .errors = { Project::errorWithoutPosition(path, {}, std::move(message), kind) } };
}

/**
 * Add to @p errors where the name and the version in @p parsed, read from
 * @p file, are not those of the directories of its @p place. What could not be
 * read has an error already.
 */
void reportMisplaced(const std::filesystem::path& file, const MoldPlace& place, const ParsedMold& parsed, std::vector<ManifestError>& errors)
{
    const auto report = [&](const std::string& key, const SourcePosition position, const std::string& expected, const std::string& directory) {
        if (directory != expected) {
            std::string message = "belongs in the directory '" + expected;
            message += "', not '";
            message += directory;
            message += '\'';
            errors.push_back(ManifestError{ .file = file,
                                            .position = position,
                                            .key = key,
                                            .message = std::move(message),
                                            .kind = ManifestErrorKind::Invalid });
        }
    };
    if (! parsed.mold.name.empty()) {
        report("name", parsed.positions.name, parsed.mold.name, place.package);
    }
    if (parsed.versionDirectory.has_value()) {
        report("version", parsed.positions.version, *parsed.versionDirectory, place.version);
    }
}

/**
 * Add to @p errors the dependencies of @p parsed, read from @p file, that
 * the channel of its @p place does not have.
 */
void reportDependenciesOutside(const std::filesystem::path& file,
                               const MoldPlace& place,
                               const ParsedMold& parsed,
                               std::vector<ManifestError>& errors)
{
    for (const MoldDependency& dependency : parsed.mold.dependencies) {
        if (! hasPackage(place.channel, dependency.name)) {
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
        const char* message = (text.error() == File::ReadFailure::CannotOpen) ? "cannot open the mold" : "cannot read the mold";
        return { Project::errorWithoutPosition(file, {}, message, ManifestErrorKind::Unreadable) };
    }
    ParsedMold parsed = parseMold(*text, file);
    std::vector<ManifestError> errors = std::move(parsed.errors);
    const MoldPlace place = placeOf(file);
    reportMisplaced(file, place, parsed, errors);
    reportDependenciesOutside(file, place, parsed, errors);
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
    return nothingChecked(file, std::string{ "is not a mold; the molds of a channel are at " } + ChannelLayout, ManifestErrorKind::Invalid);
}

MoldCheckResult checkChannel(const std::filesystem::path& directory)
{
    const auto files = moldFilesIn(directory);
    if (! files.has_value()) {
        return nothingChecked(files.error().path, "cannot read the directory: " + files.error().code.message(), ManifestErrorKind::Unreadable);
    }
    if (files->empty()) {
        return nothingChecked(directory, std::string{ "has no molds; the molds of a channel are at " } + ChannelLayout, ManifestErrorKind::Invalid);
    }
    MoldCheckResult result{ .checked = files->size(), .errors = {} };
    for (const std::filesystem::path& file : *files) {
        std::ranges::move(errorsIn(file), std::back_inserter(result.errors));
    }
    return result;
}

}  // namespace scrap::Mold
