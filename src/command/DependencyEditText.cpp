#include "command/DependencyEditText.h"

#include "command/DependencyUpdateText.h"
#include "command/PrintableText.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/ManifestEdit.h"
#include "project/ManifestError.h"
#include "project/ProjectLocator.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Command {

std::string renderAlreadyDeclared(const std::string_view name)
{
    std::string text = "error: the project already has a dependency '" + printableTypedEcho(name) + "'\nhint: to take it from another place, change it in ";
    text += Project::ManifestFileName;
    text += '\n';
    return text;
}

std::string renderUndeclarable(const std::string_view name, const Project::ManifestError& error)
{
    std::string text = "error: cannot add the dependency '" + printableTypedEcho(name) + "': ";
    text += printableText(error.key);
    text += ' ';
    text += printableText(error.message);
    text += "\nhint: correct the command line and run the command again\n";
    return text;
}

std::string renderNotEditable()
{
    std::string text = "error: cannot edit the dependencies in ";
    text += Project::ManifestFileName;
    text += ", as they are not written below [dependencies]\nhint: write them there, each on a line of its own, or edit ";
    text += Project::ManifestFileName;
    text += " by hand\n";
    return text;
}

std::string renderAddition(const std::string_view name, const Project::Lockfile& before, const Project::Lockfile& after)
{
    std::string text;
    if (std::ranges::contains(before.dependencies, name, &Project::LockedDependency::name)) {
        text = "Added '" + printableName(name) + "'\n";
    }
    if (before != after) {
        text += renderLockfileChanges(before, after);
    }
    return text;
}

std::string renderAddedWithoutBuild(const Project::DependencyRequest& request)
{
    const std::string name = printableName(request.name);
    std::string text = "warning: nothing says how to build the dependency '" + name + "': it has no ";
    text += Project::ManifestFileName;
    text += " or CMakeLists.txt\nnote: its files are at '";
    text += printablePath(request.path);
    text += "'\nhint: list its sources as src in [dependencies.";
    text += name;
    text += ".lib] of ";
    text += Project::ManifestFileName;
    text += ", and its headers as include-dirs in [dependencies.";
    text += name;
    text += ".lib.public]\n";
    return text;
}

std::string renderBuildWrittenByHand(const std::string_view name)
{
    std::string text = "note: this command writes no such keys; declare '" + printableName(name) + "' in ";
    text += Project::ManifestFileName;
    text += " by hand to give them\n";
    return text;
}

std::string renderNotDeclared(const std::string_view name, const Project::Lockfile& lockfile)
{
    std::string text = "error: ";
    text += Project::ManifestFileName;
    text += " has no dependency '" + printableTypedEcho(name) + "'\n";
    if (std::ranges::contains(lockfile.dependencies, name, &Project::LockedDependency::name)) {
        text += "hint: it is a dependency of another one; remove that one, which takes it along\n";
    } else {
        text += "hint: name one that [dependencies] declares\n";
    }
    return text;
}

std::string renderRemoval(const std::string_view name, const Project::Lockfile& before, const Project::Lockfile& after)
{
    std::string text;
    if (std::ranges::contains(after.dependencies, name, &Project::LockedDependency::name)) {
        text = "Removed '" + printableName(name) + "' from ";
        text += Project::ManifestFileName;
        text += "; another dependency still uses it\n";
    } else if (! std::ranges::contains(before.dependencies, name, &Project::LockedDependency::name)) {
        text = "Removed '" + printableName(name) + "'\n";
    }
    if (before != after) {
        text += renderLockfileChanges(before, after);
    }
    return text;
}

std::string renderCommentsKept(const std::string_view name, const std::vector<Project::LineRange>& comments)
{
    std::string text;
    for (const Project::LineRange& lines : comments) {
        text += "note: the comment next to it is kept, at ";
        text += Project::ManifestFileName;
        text += ":" + std::to_string(lines.first);
        if (lines.last != lines.first) {
            text += "-" + std::to_string(lines.last);
        }
        text += "; remove it if it is about '" + printableName(name) + "' alone\n";
    }
    return text;
}

}  // namespace scrap::Command
