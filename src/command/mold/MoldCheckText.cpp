#include "command/mold/MoldCheckText.h"

#include "command/PrintableText.h"
#include "command/ProgressLine.h"
#include "json/JsonText.h"
#include "json/JsonValue.h"
#include "mold/MoldCheck.h"
#include "project/ManifestError.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace scrap::Command {

namespace {

/// The version of the JSON form, raised when a reader of the last one would be misled.
constexpr std::size_t FormVersion = 1;

std::string counted(const std::size_t count, const std::string_view noun)
{
    return std::to_string(count) + ' ' + std::string{ noun } + ((count == 1) ? "" : "s");
}

Json::Value numberValue(const std::size_t number)
{
    return Json::Value{ Json::Number{ std::to_string(number) } };
}

Json::Value errorValue(const Project::ManifestError& error)
{
    const std::optional<Project::SourcePosition> position = error.position;
    return Json::Value{ Json::Object{
        { .name = "file", .value = { error.file.string() } },
        { .name = "line", .value = position.has_value() ? numberValue(position->line) : Json::Value{} },
        { .name = "column", .value = position.has_value() ? numberValue(position->column) : Json::Value{} },
        { .name = "key", .value = error.key.empty() ? Json::Value{} : Json::Value{ error.key } },
        { .name = "message", .value = { error.message } },
    } };
}

}  // anonymous namespace

std::string renderMoldCheck(const Mold::MoldCheckResult& result)
{
    std::string text;
    for (const Project::ManifestError& error : result.errors) {
        text += printableText(Project::describe(error)) + '\n';
    }
    if (result.errors.empty()) {
        text += alignedVerb("Checked") + ' ' + counted(result.checked, "mold") + '\n';
    } else if (result.checked > 0) {
        text += "error: " + counted(result.errors.size(), "problem") + " in " + counted(result.checked, "mold") + '\n';
    }
    return text;
}

std::string renderMoldCheckAsJson(const Mold::MoldCheckResult& result)
{
    Json::Array errors;
    for (const Project::ManifestError& error : result.errors) {
        errors.push_back(errorValue(error));
    }
    const Json::Value report{ Json::Object{
        { .name = "version", .value = numberValue(FormVersion) },
        { .name = "checked", .value = numberValue(result.checked) },
        { .name = "errors", .value = { std::move(errors) } },
    } };
    return Json::toText(report) + '\n';
}

}  // namespace scrap::Command
