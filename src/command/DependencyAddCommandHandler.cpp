#include "command/DependencyAddCommandHandler.h"

#include "command/DependencyDiagnostic.h"
#include "command/DependencyEditText.h"
#include "command/DependencyFetch.h"
#include "command/DependencyOptions.h"
#include "command/DependencyResolution.h"
#include "command/DependencySourceOptions.h"
#include "command/ExitCode.h"
#include "command/InvocationContext.h"
#include "command/ManifestChange.h"
#include "command/ParsedOptions.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "project/ManifestEdit.h"
#include "project/ManifestParser.h"
#include "project/ProjectLoader.h"
#include "project/ProjectLocator.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * A manifest that declares the dependency being added.
 */
struct EditedManifest {
    std::string text;
    Project::Manifest manifest;
};

/**
 * @p text, that of scrap.toml of @p project, with @p dependency declared, or
 * the exit code (1) of the failure reported on standard error.
 */
std::expected<EditedManifest, int> declared(const Project::LoadedProject& project, const std::string& text, const Project::NewDependency& dependency)
{
    auto edited = Project::withDependency(text, dependency);
    if (! edited.has_value()) {
        std::cerr << renderNotEditable();
        return std::unexpected(1);
    }
    auto manifest = Project::parseManifest(*edited, project.root / Project::ManifestFileName);
    if (! manifest.has_value()) {
        std::cerr << renderUndeclarable(dependency.name, manifest.error());
        return std::unexpected(1);
    }
    return EditedManifest{ .text = std::move(*edited), .manifest = std::move(*manifest) };
}

/**
 * Fetch @p dependency, when it is fetched, and state what it is: the SHA-256
 * of an archive in @p dependency, and a commit in @p lockfile. The failure is
 * reported on standard error, and its exit code (1) returned.
 */
std::expected<void, int> fix(const RuntimeEnvironment& env, const std::string& projectName, Project::NewDependency& dependency, Project::Lockfile& lockfile)
{
    Project::DependencyRequest request{ .name = dependency.name, .requiredBy = projectName, .path = {}, .remote = std::nullopt };
    if (const auto* git = std::get_if<Project::GitSource>(&dependency.source); git != nullptr) {
        request.remote = *git;
    } else if (const auto* url = std::get_if<Project::UrlSource>(&dependency.source); url != nullptr) {
        request.remote = *url;
    }
    if (! request.remote.has_value()) {
        return {};
    }
    auto content = obtainContent(env, lockfile, request, *request.remote);
    if (! content.has_value()) {
        std::cerr << renderDependencyGraphError(Project::DependencyNotFetched{ .request = std::move(request), .failure = std::move(content.error()) });
        return std::unexpected(1);
    }
    if (const auto* archive = std::get_if<Project::FetchedArchive>(&*content); archive != nullptr) {
        dependency.source = Project::UrlSource{ .url = archive->url, .sha256 = archive->sha256 };
        return {};
    }
    const auto& commit = std::get<Project::FetchedCommit>(*content);
    std::erase_if(lockfile.dependencies, [&dependency](const Project::LockedDependency& locked) {
        return locked.name == dependency.name;
    });
    lockfile.dependencies.push_back({ .name = dependency.name, .source = Project::LockedGit{ .source = commit.source, .commit = commit.commit } });
    return {};
}

/**
 * The request for the dependency @p name of the project @p projectName, when
 * @p error is that nothing says how to build it.
 */
std::optional<Project::DependencyRequest> requestWithoutBuild(const Project::DependencyGraphError& error, const std::string& name, const std::string& projectName)
{
    const auto* undefined = std::get_if<Project::DependencyWithoutBuild>(&error);
    if (undefined == nullptr || undefined->request.name != name || undefined->request.requiredBy != projectName) {
        return std::nullopt;
    }
    return undefined->request;
}

/**
 * A dependency that was added to the manifest and resolved, with what the
 * files are to hold.
 */
struct Addition {
    std::string text;
    Project::Lockfile lockfile;
    /// The request for the dependency, when nothing says how to build it.
    std::optional<Project::DependencyRequest> withoutBuild;
};

/**
 * Resolve every dependency of @p project once @p dependency is declared in
 * @p text, that of its scrap.toml, keeping to @p before. The failure is
 * reported on standard error, and its exit code (1) returned.
 */
std::expected<Addition, int> resolveWith(const RuntimeEnvironment& env,
                                         const Project::LoadedProject& project,
                                         const std::string& text,
                                         const Project::Lockfile& before,
                                         Project::NewDependency dependency)
{
    const std::string& projectName = project.manifest.package.name;
    // What cannot be declared is reported before anything is fetched for it.
    if (const auto edited = declared(project, text, dependency); ! edited.has_value()) {
        return std::unexpected(edited.error());
    }
    Project::Lockfile fixed = before;
    if (const auto known = fix(env, projectName, dependency, fixed); ! known.has_value()) {
        return std::unexpected(known.error());
    }
    auto edited = declared(project, text, dependency);
    if (! edited.has_value()) {
        return std::unexpected(edited.error());
    }

    const Project::SourceObtainers obtainers = sourceObtainersFor(env, fixed, DependencyOptions{});
    auto graph = Project::resolveDependencyGraph(project.root, edited->manifest, obtainers);
    auto withoutBuild = graph.has_value() ? std::nullopt : requestWithoutBuild(graph.error(), dependency.name, projectName);
    if (withoutBuild.has_value()) {
        dependency.form = Project::DeclarationForm::Table;
        edited = declared(project, text, dependency);
        if (! edited.has_value()) {
            return std::unexpected(edited.error());
        }
        // The definition to be written by hand settles nothing that scrap.lock holds.
        std::ranges::find(edited->manifest.dependencies, dependency.name, &Project::Dependency::name)->definition = Project::LibraryDefinition{};
        graph = Project::resolveDependencyGraph(project.root, edited->manifest, obtainers);
    }
    if (! graph.has_value()) {
        std::cerr << renderDependencyGraphError(graph.error());
        return std::unexpected(1);
    }
    return Addition{ .text = std::move(edited->text), .lockfile = Project::lockfileOf(*graph), .withoutBuild = std::move(withoutBuild) };
}

}  // anonymous namespace

int DependencyAddCommandHandler::execute(const InvocationContext& ctx)
{
    auto requested = requestedSource(ctx.options);
    if (! requested.has_value()) {
        std::cerr << requested.error();
        return UsageErrorExitCode;
    }
    const auto project = Project::loadProject(ctx.env->workingDirectory);
    if (! project.has_value()) {
        std::cerr << renderProjectError(project.error());
        return 1;
    }
    const std::string& name = ctx.options.positional.front();
    if (std::ranges::contains(project->manifest.dependencies, name, &Project::Dependency::name)) {
        std::cerr << renderAlreadyDeclared(name);
        return 1;
    }
    const auto text = readManifestText(*project);
    if (! text.has_value()) {
        return text.error();
    }
    const auto before = readLockfile(*project);
    if (! before.has_value()) {
        return before.error();
    }
    const auto addition = resolveWith(*ctx.env, *project, *text, *before, Project::NewDependency{ .name = name, .source = sourceFrom(std::move(*requested), ctx.env->workingDirectory, project->root), .forwardsPublicSettings = isGiven(ctx.options, PublicOption), .form = Project::DeclarationForm::Line });
    if (! addition.has_value()) {
        return addition.error();
    }
    const ManifestChange change{ .textBefore = *text, .text = addition->text, .lockfileBefore = *before, .lockfile = addition->lockfile };
    if (const auto written = writeChange(*project, change); ! written.has_value()) {
        return written.error();
    }
    std::cerr << renderAddition(name, change.lockfileBefore, change.lockfile);
    if (const auto& withoutBuild = addition->withoutBuild; withoutBuild.has_value()) {
        std::cerr << renderAddedWithoutBuild(*withoutBuild);
    }
    return 0;
}

}  // namespace scrap::Command
