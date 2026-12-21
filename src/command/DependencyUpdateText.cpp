#include "command/DependencyUpdateText.h"

#include "command/PrintableText.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace scrap::Command {

namespace {

/// How many digits of a commit tell it apart for a reader.
constexpr std::size_t ShownCommitLength = 12;

/**
 * The refusal to update @p name for @p reason, with @p hint as the next step.
 */
std::string refusal(const std::string_view name, const std::string_view reason, const std::string_view hint)
{
    std::string text = "error: cannot update the dependency '" + printableTypedEcho(name) + "': ";
    text += reason;
    text += "\nhint: ";
    text += hint;
    text += "\n";
    return text;
}

/**
 * The entry for @p name in @p lockfile, or null when it has none.
 */
const Project::LockedDependency* entryOf(const Project::Lockfile& lockfile, const std::string_view name)
{
    const auto entry = std::ranges::find(lockfile.dependencies, name, &Project::LockedDependency::name);
    return entry == lockfile.dependencies.end() ? nullptr : &*entry;
}

/**
 * The start of the commit @p dependency is fixed at, or nothing when it is
 * not a git dependency.
 */
std::optional<std::string> shownCommit(const Project::LockedDependency& dependency)
{
    const auto* git = std::get_if<Project::LockedGit>(&dependency.source);
    if (git == nullptr) {
        return std::nullopt;
    }
    return git->commit.substr(0, ShownCommitLength);
}

/**
 * The line for @p now, which was @p before in scrap.lock.
 */
std::string renderChanged(const Project::LockedDependency& before, const Project::LockedDependency& now)
{
    std::string text = "Updated '" + printableName(now.name) + "'";
    const auto from = shownCommit(before);
    const auto to = shownCommit(now);
    if (from.has_value() && to.has_value() && (from != to)) {
        text += " from " + *from + " to " + *to;
    }
    return text + "\n";
}

/**
 * The line for @p now, which scrap.lock did not hold.
 */
std::string renderAdded(const Project::LockedDependency& now)
{
    std::string text = "Added '" + printableName(now.name) + "'";
    if (const auto commit = shownCommit(now); commit.has_value()) {
        text += " at " + *commit;
    }
    return text + "\n";
}

/**
 * The line for the toolchain @p now, which was @p before in scrap.lock, or
 * nothing when they are the same.
 */
std::string renderToolchainChange(const std::optional<Project::LockedToolchain>& before, const std::optional<Project::LockedToolchain>& now)
{
    if (before == now) {
        return {};
    }
    if (! now.has_value()) {
        return "Removed the toolchain\n";
    }
    const std::string name = "'" + printableText(now->name) + "'";
    if (! before.has_value()) {
        return "Added the toolchain " + name + "\n";
    }
    if (before->name == now->name) {
        return "Updated the digests of the toolchain " + name + "\n";
    }
    std::string text = "Updated the toolchain from '" + printableText(before->name);
    text += "' to ";
    text += name;
    text += "\n";
    return text;
}

}  // anonymous namespace

std::optional<std::string> renderUpdateRefusal(const std::string_view name, const Project::Lockfile& before, const Project::DependencyGraph& graph)
{
    const auto found = std::ranges::find(graph.dependencies, name, &Project::ResolvedDependency::name);
    if (found == graph.dependencies.end()) {
        if (entryOf(before, name) != nullptr) {
            return std::nullopt;
        }
        return "error: the project has no dependency '" + printableTypedEcho(name) + "'\nhint: name one that " + std::string{ Project::LockfileName } + " holds, or none to update every git dependency\n";
    }
    const Project::ResolvedDependency& dependency = *found;
    if (dependency.partOf.has_value()) {
        const std::string holder = printableName(*dependency.partOf);
        return refusal(name, "it is a part of '" + holder + "'", "update '" + holder + "' instead");
    }
    if (! dependency.fetched.has_value()) {
        return refusal(name, "it is at a path of this machine, which is used as it is", "leave it out");
    }
    const auto* git = std::get_if<Project::FetchedCommit>(&*dependency.fetched);
    if (git == nullptr) {
        return refusal(name, "it is an archive at a URL", "change the url and sha256 it is declared with to use another archive");
    }
    if (git->source.point == Project::GitPointKind::Commit) {
        return refusal(name, "it is declared with the commit to use", "change the rev it is declared with to use another commit");
    }
    return std::nullopt;
}

std::string renderToolchainUpdatedAlone()
{
    return "error: --toolchain updates the toolchain alone, and takes no dependency\n"
           "hint: run the command once with --toolchain, and once with the dependencies\n";
}

std::string renderNoToolchainToUpdate()
{
    return "error: the project names no toolchain\n"
           "hint: name one under [toolchain] in scrap.toml, such as name = \"gcc@15\"\n";
}

std::string renderLockfileChanges(const Project::Lockfile& before, const Project::Lockfile& after)
{
    std::string text = renderToolchainChange(before.toolchain, after.toolchain);
    for (const Project::LockedDependency& now : after.dependencies) {
        const Project::LockedDependency* const held = entryOf(before, now.name);
        if (held == nullptr) {
            text += renderAdded(now);
        } else if (*held != now) {
            text += renderChanged(*held, now);
        }
    }
    for (const Project::LockedDependency& held : before.dependencies) {
        if (entryOf(after, held.name) == nullptr) {
            text += "Removed '" + printableName(held.name) + "'\n";
        }
    }
    if (text.empty()) {
        return "Nothing to update: " + std::string{ Project::LockfileName } + " is up to date\n";
    }
    return text;
}

}  // namespace scrap::Command
