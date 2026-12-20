#include "command/DependencyRemoveCommandHandler.h"

#include "command/DependencyDiagnostic.h"
#include "command/DependencyEditText.h"
#include "command/DependencyResolution.h"
#include "command/EditedResolution.h"
#include "command/InvocationContext.h"
#include "command/ManifestChange.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "project/Manifest.h"
#include "project/ManifestEdit.h"
#include "project/ManifestParser.h"
#include "project/ProjectLoader.h"
#include "project/ProjectLocator.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <string>
#include <utility>

namespace scrap::Command {

int DependencyRemoveCommandHandler::execute(const InvocationContext& ctx)
{
    const auto project = Project::loadProject(ctx.env->workingDirectory);
    if (! project.has_value()) {
        std::cerr << renderProjectError(project.error());
        return 1;
    }
    const auto before = readLockfile(*project);
    if (! before.has_value()) {
        return before.error();
    }
    const std::string& name = ctx.options.positional.front();
    if (! std::ranges::contains(project->manifest.dependencies, name, &Project::Dependency::name)) {
        std::cerr << renderNotDeclared(name, *before);
        return 1;
    }
    const auto text = readManifestText(*project);
    if (! text.has_value()) {
        return text.error();
    }
    const auto edited = Project::withoutDependency(*text, name);
    if (! edited.has_value()) {
        std::cerr << renderNotEditable();
        return 1;
    }
    auto manifest = Project::parseManifest(edited->text, project->root / Project::ManifestFileName);
    if (! manifest.has_value()) {
        std::cerr << renderProjectError(manifest.error());
        return 1;
    }

    const Project::LoadedProject without{ .root = project->root, .manifest = std::move(*manifest) };
    const auto resolution = resolveEdited(*ctx.env, without, *before);
    if (! resolution.has_value()) {
        std::cerr << renderDependencyGraphError(resolution.error());
        return 1;
    }
    const ManifestChange change{ .textBefore = *text, .text = edited->text, .lockfileBefore = *before, .lockfile = resolution->lockfile };
    if (const auto written = writeChange(*project, change); ! written.has_value()) {
        return written.error();
    }
    std::cerr << renderRemoval(name, change.lockfileBefore, change.lockfile) << renderCommentsKept(name, edited->commentsKept);
    return 0;
}

}  // namespace scrap::Command
