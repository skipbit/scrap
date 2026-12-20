#include "command/DependencySourceOptions.h"

#include "command/ParsedOptions.h"
#include "project/Manifest.h"

#include <array>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

constexpr std::array<std::string_view, 3> SourceOptions{ GitOption, UrlOption, PathOption };

constexpr std::array<std::string_view, 3> PointOptions{ TagOption, BranchOption, RevOption };

constexpr std::string_view UsageHint = "hint: run the command with --help to list its options\n";

/**
 * An option with the value it was given.
 */
struct GivenOption {
    std::string_view name;
    std::string value;
};

/**
 * Those of @p names that @p options gives.
 */
std::vector<GivenOption> givenAmong(const ParsedOptions& options, const std::span<const std::string_view> names)
{
    std::vector<GivenOption> given;
    for (const std::string_view name : names) {
        const auto found = options.named.find(std::string{ name });
        const auto* value = (found == options.named.end()) ? nullptr : std::get_if<std::string>(&found->second);
        if (value != nullptr) {
            given.push_back({ .name = name, .value = *value });
        }
    }
    return given;
}

/**
 * That the command takes only one of @p given.
 */
std::string tooMany(const std::vector<GivenOption>& given)
{
    std::string text = "error: --" + std::string{ given[1].name };
    text += " cannot be given with --";
    text += given[0].name;
    text += '\n';
    text += UsageHint;
    return text;
}

/**
 * The kind of point that @p option, one of PointOptions, names.
 */
Project::GitPointKind pointKindOf(const std::string_view option)
{
    if (option == TagOption) {
        return Project::GitPointKind::Tag;
    }
    return (option == BranchOption) ? Project::GitPointKind::Branch : Project::GitPointKind::Commit;
}

}  // anonymous namespace

std::expected<Project::DependencySource, std::string> requestedSource(const ParsedOptions& options)
{
    const std::vector<GivenOption> sources = givenAmong(options, SourceOptions);
    const std::vector<GivenOption> points = givenAmong(options, PointOptions);
    if (sources.empty()) {
        return std::unexpected("error: nothing says where the dependency comes from\nhint: give --git <url>, --url <url> or --path <path>\n");
    }
    if (sources.size() > 1) {
        return std::unexpected(tooMany(sources));
    }
    if (points.size() > 1) {
        return std::unexpected(tooMany(points));
    }
    const GivenOption& source = sources.front();
    if (source.name == GitOption) {
        Project::GitSource git{ .repository = source.value, .point = Project::GitPointKind::DefaultBranch, .pointName = {} };
        if (! points.empty()) {
            git.point = pointKindOf(points.front().name);
            git.pointName = points.front().value;
        }
        return git;
    }
    if (! points.empty()) {
        return std::unexpected(tooMany({ source, points.front() }));
    }
    if (source.name == UrlOption) {
        return Project::UrlSource{ .url = source.value, .sha256 = std::nullopt };
    }
    return Project::PathSource{ .path = source.value };
}

Project::DependencySource sourceFrom(Project::DependencySource source, const std::filesystem::path& workingDirectory, const std::filesystem::path& projectRoot)
{
    auto* local = std::get_if<Project::PathSource>(&source);
    if (local == nullptr || local->path.empty() || local->path.is_absolute()) {
        return source;
    }
    std::error_code ec;
    const std::filesystem::path from = std::filesystem::weakly_canonical(workingDirectory, ec);
    std::filesystem::path place = ((ec ? workingDirectory : from) / local->path).lexically_normal();
    if (! place.has_filename()) {
        place = place.parent_path();
    }
    local->path = place.lexically_relative(projectRoot);
    return source;
}

}  // namespace scrap::Command
