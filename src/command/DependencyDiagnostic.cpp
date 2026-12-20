#include "command/DependencyDiagnostic.h"

#include "command/PrintableText.h"
#include "command/WriteFailureHint.h"
#include "project/DependencyGraph.h"
#include "project/LanguageStandard.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"
#include "project/ProjectLocator.h"
#include "project/SourceCollector.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

namespace scrap::Command {

namespace {

/**
 * What @p point is, before its name.
 */
std::string_view describePoint(const Project::GitPointKind point)
{
    switch (point) {
    case Project::GitPointKind::DefaultBranch:
        return "the default branch";
    case Project::GitPointKind::Tag:
        return "tag";
    case Project::GitPointKind::Branch:
        return "branch";
    case Project::GitPointKind::Commit:
        return "commit";
    }
    std::unreachable();
}

/**
 * "from '<url>'", with the tag, branch or commit of a git repository that
 * names one.
 */
std::string describeRemote(const Project::RemoteSource& remote)
{
    if (const auto* url = std::get_if<Project::UrlSource>(&remote); url != nullptr) {
        return "from '" + printableText(url->url) + "'";
    }
    const auto& git = std::get<Project::GitSource>(remote);
    std::string text = "from '" + printableText(git.repository) + "'";
    if (git.point != Project::GitPointKind::DefaultBranch) {
        text += " at ";
        text += describePoint(git.point);
        text += " '";
        text += printableText(git.pointName);
        text += '\'';
    }
    return text;
}

/**
 * "the dependency '<name>' of '<project>' at '<path>'", or where it is from
 * for one fetched, naming the dependency @p request asks for.
 */
std::string describeRequest(const Project::DependencyRequest& request)
{
    std::string text = "the dependency '";
    text += printableName(request.name);
    text += "' of '";
    text += printableName(request.requiredBy);
    text += "' ";
    if (request.remote.has_value()) {
        text += describeRemote(*request.remote);
    } else {
        text += "at '";
        text += printablePath(request.path);
        text += '\'';
    }
    return text;
}

/**
 * The line that says where a fetched dependency is kept, for a report on
 * what it holds; nothing for any other.
 */
std::string placeNote(const Project::DependencyRequest& request)
{
    if (! request.remote.has_value() || request.path.empty()) {
        return {};
    }
    std::string text = "note: it is kept at '";
    text += printablePath(request.path);
    text += "'\n";
    return text;
}

/**
 * The key of the manifest that says where @p request is: git, url or path.
 */
std::string_view sourceKeyOf(const Project::DependencyRequest& request)
{
    if (! request.remote.has_value()) {
        return "path";
    }
    return std::holds_alternative<Project::GitSource>(*request.remote) ? "git" : "url";
}

/**
 * Where @p request names a project: the project itself when nothing asked
 * for it, or as describeRequest() names it.
 */
std::string describeProject(const Project::DependencyRequest& request)
{
    if (request.requiredBy.empty()) {
        std::string text = "the project '";
        text += printableName(request.name);
        text += "' itself";
        return text;
    }
    return describeRequest(request);
}

std::string render(const Project::ProjectUnresolved& error)
{
    std::string text = "error: cannot resolve the project directory '";
    text += printablePath(error.root);
    text += "': ";
    text += error.reason;
    text += "\nhint: check that the project directory and those above it can be read\n";
    return text;
}

std::string render(const Project::DependencyUnreadable& error)
{
    std::string text = "error: cannot read ";
    text += describeRequest(error.request);
    text += ": ";
    text += error.reason;
    text += '\n';
    text += placeNote(error.request);
    text += "hint: point ";
    text += sourceKeyOf(error.request);
    text += " at the directory of the dependency\n";
    return text;
}

std::string render(const Project::DependencyManifestInvalid& error)
{
    std::string text = printableText(Project::describe(error.error));
    text += "\nnote: ";
    text += Project::ManifestFileName;
    text += " of ";
    text += describeRequest(error.request);
    text += '\n';
    text += placeNote(error.request);
    text += "hint: correct the ";
    text += Project::ManifestFileName;
    text += " of the dependency and run the command again\n";
    return text;
}

std::string render(const Project::DependencyWithoutBuild& error)
{
    std::string text = "error: nothing says how to build ";
    text += describeRequest(error.request);
    text += ": it has no ";
    text += Project::ManifestFileName;
    text += " or CMakeLists.txt\n";
    text += placeNote(error.request);
    text += "hint: define how to build it in [dependencies.";
    text += printableName(error.request.name);
    text += ".lib], or point ";
    text += sourceKeyOf(error.request);
    text += " at a scrap project\n";
    return text;
}

std::string render(const Project::DependencyWithoutCmakeLists& error)
{
    std::string text = "error: ";
    text += describeRequest(error.request);
    text += " is to be built with CMake, and has no CMakeLists.txt\n";
    text += placeNote(error.request);
    text += "hint: remove build = \"cmake\", or point ";
    text += sourceKeyOf(error.request);
    text += " at a directory with a CMakeLists.txt\n";
    return text;
}

std::string render(const Project::DependencyNamedOtherwise& error)
{
    std::string text = "error: ";
    text += describeRequest(error.request);
    text += " is the project '";
    text += printableName(error.packageName);
    text += "'\n";
    text += placeNote(error.request);
    text += "hint: name the dependency '";
    text += printableName(error.packageName);
    text += "', or point ";
    text += sourceKeyOf(error.request);
    text += " at the project '";
    text += printableName(error.request.name);
    text += "'\n";
    return text;
}

std::string render(const Project::DependencyWithoutLibrary& error)
{
    std::string text = "error: ";
    text += describeRequest(error.request);
    text += " builds no library\n";
    text += placeNote(error.request);
    text += "hint: add a [[lib]] section to the ";
    text += Project::ManifestFileName;
    text += " of the dependency\n";
    return text;
}

std::string render(const Project::DependencyWithSeveralLibraries& error)
{
    std::string text = "error: ";
    text += describeRequest(error.request);
    text += " builds more than one library\n";
    text += placeNote(error.request);
    text += "hint: build the other libraries of the dependency as projects of their own\n";
    return text;
}

std::string render(const Project::DependencyCmakeKeysUnused& error)
{
    std::string text = "error: ";
    text += describeRequest(error.request);
    text += " is a scrap project, which uses no libs or cmake-args\n";
    text += placeNote(error.request);
    text += "hint: remove them from [dependencies], or add build = \"cmake\" to have CMake build the dependency\n";
    return text;
}

std::string render(const Project::DependencyConflict& error)
{
    std::string text = "error: the name '";
    text += printableName(error.second.name);
    text += "' names two projects: ";
    text += describeProject(error.first);
    text += ", and ";
    text += describeRequest(error.second);
    text += "\nhint: point every dependency of that name at one project\n";
    return text;
}

std::string render(const Project::DependencyBuiltTwoWays& error)
{
    const std::string name = printableName(error.second.name);
    std::string text = "error: two declarations build the dependency '";
    text += name;
    text += "' differently: ";
    text += describeRequest(error.first);
    text += ", and ";
    text += describeRequest(error.second);
    text += "\nhint: give each the same build, libs, cmake-args and [dependencies.";
    text += name;
    text += ".lib], the last from projects of the same std and c-std, or declare it in one project alone\n";
    return text;
}

std::string render(const Project::DependencyCycle& error)
{
    std::string text = "error: the dependencies form a cycle: ";
    for (const std::string& name : error.names) {
        if (&name != &error.names.front()) {
            text += " -> ";
        }
        text += printableName(name);
    }
    text += "\nhint: remove one of the dependencies of the cycle\n";
    return text;
}

std::string render(const Project::DependencyNotFetched& error)
{
    std::string text = (error.failure.step == Project::ObtainStep::Store) ? "error: cannot store " : "error: cannot fetch ";
    text += describeRequest(error.request);
    text += ": ";
    text += printableText(error.failure.reason);
    text += '\n';
    text += error.failure.note;
    text += error.failure.hint;
    return text;
}

std::string render(const Project::DependencyOutsideFetched& error)
{
    const std::string fetched = printableName(error.fetched);
    std::string text = "error: ";
    text += describeRequest(error.request);
    text += " is outside the fetched dependency '";
    text += fetched;
    text += "'\nnote: '";
    text += fetched;
    text += "' is kept at '";
    text += printablePath(error.fetchedRoot);
    text += "'\nhint: use a version of '";
    text += fetched;
    text += "' that holds every path dependency it declares\n";
    return text;
}

/**
 * That @p compiler cannot build @p standard, which @p dependency states
 * under @p key, and the two ways out of it.
 */
std::string unsupportedStandard(const std::filesystem::path& compiler,
                                const std::string_view standard,
                                const std::string_view key,
                                const Project::DependencyPlacement& dependency)
{
    std::string text = "error: '";
    text += printablePath(compiler);
    text += "' does not support ";
    text += standard;
    text += ", which the dependency '";
    text += printableName(dependency.name);
    text += "' states\nhint: use a newer compiler, or set ";
    text += key;
    text += " in ";
    text += printablePath(dependency.root / Project::ManifestFileName);
    text += " to an older standard\n";
    return text;
}

}  // anonymous namespace

std::string renderDependencyGraphError(const Project::DependencyGraphError& error)
{
    return std::visit(
        [](const auto& each) {
        return render(each);
    },
        error);
}

std::string renderLockfileError(const Project::ManifestError& error)
{
    std::string text = printableText(Project::describe(error));
    if (error.kind == Project::ManifestErrorKind::Unreadable) {
        text += "\nhint: check that ";
        text += Project::LockfileName;
        text += " is a readable file\n";
    } else {
        text += "\nhint: correct ";
        text += Project::LockfileName;
        text += ", or remove it to have the build write it again\n";
    }
    return text;
}

std::string renderLockfileWriteFailure(const std::error_code& code)
{
    std::string text = "error: cannot write ";
    text += Project::LockfileName;
    text += ": ";
    text += code.message();
    text += '\n';
    text += sharedWriteHint(code).value_or("hint: check that the project directory can be written\n");
    return text;
}

std::string renderLockfileChangedMeanwhile()
{
    std::string text = "error: cannot write ";
    text += Project::LockfileName;
    text += ": it has changed since this command read it\nhint: run the command again\n";
    return text;
}

std::string lockedHint()
{
    std::string text = "hint: run the command once without --locked to update ";
    text += Project::LockfileName;
    text += '\n';
    return text;
}

namespace {

/**
 * The lines saying how the toolchain of scrap.lock (@p before) differs from
 * the one the build uses (@p after), if it does.
 */
std::string toolchainOutdated(const std::optional<Project::LockedToolchain>& before, const std::optional<Project::LockedToolchain>& after)
{
    if (before == after) {
        return {};
    }
    if (! after.has_value()) {
        return "note: it holds the toolchain '" + printableText(before->name) + "', and the project no longer names one\n";
    }
    if (before.has_value() && (before->name == after->name)) {
        return "note: it holds no digest of the toolchain '" + printableText(after->name) + "' for this OS and architecture\n";
    }
    return "note: it does not hold the toolchain '" + printableText(after->name) + "', which the project names\n";
}

}  // anonymous namespace

std::string renderLockfileOutdated(const Project::Lockfile& before, const Project::Lockfile& after)
{
    std::string text = "error: ";
    text += Project::LockfileName;
    text += " has to be updated, and --locked forbids it\n";
    for (const Project::LockedDependency& dependency : after.dependencies) {
        if (! std::ranges::contains(before.dependencies, dependency)) {
            text += "note: it does not hold '" + printableName(dependency.name) + "' as the project has it\n";
        }
    }
    for (const Project::LockedDependency& dependency : before.dependencies) {
        if (! std::ranges::contains(after.dependencies, dependency.name, &Project::LockedDependency::name)) {
            text += "note: it holds '" + printableName(dependency.name) + "', which the project no longer has\n";
        }
    }
    text += toolchainOutdated(before.toolchain, after.toolchain);
    text += lockedHint();
    return text;
}

std::string renderUnsupportedStandard(const std::filesystem::path& compiler,
                                      const Project::LanguageStandard standard,
                                      const Project::DependencyPlacement& dependency)
{
    return unsupportedStandard(compiler, "C++" + std::string{ Project::standardNumber(standard) }, "std", dependency);
}

std::string renderUnsupportedStandard(const std::filesystem::path& compiler,
                                      const Project::CStandard standard,
                                      const Project::DependencyPlacement& dependency)
{
    return unsupportedStandard(compiler, "C" + std::string{ Project::standardNumber(standard) }, "c-std", dependency);
}

}  // namespace scrap::Command
