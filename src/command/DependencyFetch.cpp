#include "command/DependencyFetch.h"

#include "command/DependencyDiagnostic.h"
#include "command/DependencyOptions.h"
#include "command/GitStoreText.h"
#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"
#include "command/UrlStoreText.h"
#include "fetch/CertificateBundle.h"
#include "git/GitFetch.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "store/GitStore.h"
#include "store/UrlStore.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * That the archive is not the one scrap.lock fixes, and how to take the one
 * the URL now serves.
 */
Project::SourceNotObtained describeLocked(const Store::UrlHashMismatch& error)
{
    std::string reason = "its archive has the SHA-256 " + error.actual + ", not " + error.expected + " as ";
    reason += Project::LockfileName;
    reason += " fixes it";
    std::string hint = "hint: if the archive at the URL is meant to change, remove the dependency from ";
    hint += Project::LockfileName;
    hint += " and run the command again\n";
    return { .step = Project::ObtainStep::Fetch, .reason = std::move(reason), .note = {}, .hint = std::move(hint) };
}

/**
 * The warning for @p request, whose manifest states no sha256, with the one
 * its archive has.
 */
std::string missingHashWarning(const Project::DependencyRequest& request, const Project::UrlSource& source, const std::string& sha256)
{
    std::string text = "warning: the dependency '";
    text += printableName(request.name);
    text += "' of '";
    text += printableName(request.requiredBy);
    text += "' from '";
    text += printableText(source.url);
    text += "' states no sha256, so its archive is used as fetched\nhint: add sha256 = \"";
    text += sha256;
    text += "\" to it to have the archive checked\n";
    return text;
}

/**
 * That there is nowhere to keep what is fetched.
 */
Project::SourceNotObtained nowhereToKeep()
{
    return { .step = Project::ObtainStep::Store,
             .reason = "SCRAP_HOME and HOME are both unset, so there is nowhere to keep it",
             .note = {},
             .hint = "hint: set SCRAP_HOME to the directory to keep it in, and run the command again\n" };
}

/**
 * That the lockfile does not fix the dependency as its manifest declares it,
 * and may not be changed.
 */
Project::SourceNotObtained notLocked()
{
    std::string reason{ Project::LockfileName };
    reason += " does not fix it, and --locked forbids updating that file";
    return { .step = Project::ObtainStep::Fetch, .reason = std::move(reason), .note = {}, .hint = lockedHint() };
}

/**
 * That obtaining the dependency needs the network, as @p missing says, which
 * may not be used.
 */
Project::SourceNotObtained needsNetwork(const std::string_view missing)
{
    std::string reason{ missing };
    reason += ", and --offline forbids using the network";
    return { .step = Project::ObtainStep::Fetch, .reason = std::move(reason), .note = {}, .hint = "hint: run the command once without --offline to fetch it\n" };
}

/// Why a dependency whose content is known needs the network.
constexpr std::string_view NotHeld = "it is not kept on this machine";

/**
 * The SHA-256 the archive of @p source must have, or nothing when the
 * archive has to be fetched to learn it.
 */
std::expected<std::optional<std::string>, Project::SourceNotObtained> expectedSha256Of(const Project::UrlSource& source,
                                                                                       const std::optional<std::string>& lockedSha256,
                                                                                       const DependencyOptions& options)
{
    std::optional<std::string> expected = source.sha256.has_value() ? source.sha256 : lockedSha256;
    if (options.locked && (! lockedSha256.has_value() || (lockedSha256 != expected))) {
        return std::unexpected(notLocked());
    }
    if (options.offline && ! expected.has_value()) {
        return std::unexpected(needsNetwork("the SHA-256 of its archive is not known"));
    }
    return expected;
}

/**
 * The archive @p stored, as that of a dependency.
 */
Project::UnpackedArchive unpacked(const Store::StoredUrl& stored)
{
    return { .root = Store::dependencyRoot(stored.directory), .sha256 = stored.sha256 };
}

/**
 * The archive of @p source, unpacked, for @p request.
 */
std::expected<Project::UnpackedArchive, Project::SourceNotObtained> obtainArchive(const RuntimeEnvironment& env,
                                                                                  const Project::Lockfile& lockfile,
                                                                                  const Project::DependencyRequest& request,
                                                                                  const Project::UrlSource& source,
                                                                                  const DependencyOptions& options)
{
    if (! env.scrapHome.has_value()) {
        return std::unexpected(nowhereToKeep());
    }
    const std::optional<std::string> lockedSha256 = Project::lockedSha256Of(lockfile, request.name, source.url);
    const auto expectedSha256 = expectedSha256Of(source, lockedSha256, options);
    if (! expectedSha256.has_value()) {
        return std::unexpected(expectedSha256.error());
    }
    if (options.offline) {
        const auto held = expectedSha256->and_then([&](const std::string& sha256) {
            return Store::heldUrl(*env.scrapHome, sha256);
        });
        if (! held.has_value()) {
            return std::unexpected(needsNetwork(NotHeld));
        }
        return unpacked(*held);
    }
    const bool fromLockfile = ! source.sha256.has_value() && lockedSha256.has_value();
    const auto stored = Store::obtainUrl(Store::UrlStoreRequest{ .scrapHome = *env.scrapHome,
                                                                 .url = source.url,
                                                                 .sha256 = *expectedSha256,
                                                                 .certificateBundle = Fetch::findCertificateBundle(env.certificateFile, Fetch::knownCertificateBundles()) });
    if (fromLockfile && ! stored.has_value()) {
        if (const auto* mismatch = std::get_if<Store::UrlHashMismatch>(&stored.error()); mismatch != nullptr) {
            return std::unexpected(describeLocked(*mismatch));
        }
    }
    if (! stored.has_value()) {
        return std::unexpected(describeStoreFailure(stored.error()));
    }
    return unpacked(*stored);
}

/**
 * What @p point is called where a repository is asked for it; a commit is
 * never asked for.
 */
Git::RefKind refKindOf(const Project::GitPointKind point)
{
    switch (point) {
    case Project::GitPointKind::Tag:
        return Git::RefKind::Tag;
    case Project::GitPointKind::Branch:
        return Git::RefKind::Branch;
    case Project::GitPointKind::DefaultBranch:
        return Git::RefKind::DefaultBranch;
    case Project::GitPointKind::Commit:
        break;
    }
    std::unreachable();
}

/**
 * What @p source names instead of a commit, as a message names it.
 */
std::string describeRef(const Project::GitSource& source)
{
    switch (refKindOf(source.point)) {
    case Git::RefKind::Tag:
        return "tag '" + printableText(source.pointName) + "'";
    case Git::RefKind::Branch:
        return "branch '" + printableText(source.pointName) + "'";
    case Git::RefKind::DefaultBranch:
        break;
    }
    return "the default branch";
}

/**
 * That the repository of @p source no longer has @p commit, which scrap.lock
 * fixes for the dependency @p name, and how to take the one it has now along
 * with updating those in @p updating.
 */
Project::SourceNotObtained describeLostCommit(const std::string_view name,
                                              const Project::GitSource& source,
                                              const std::string& commit,
                                              const std::vector<std::string>& updating)
{
    std::string reason = "the repository has no commit " + commit + ", which ";
    reason += Project::LockfileName;
    reason += " fixes";
    std::string hint = "hint: to use the commit " + describeRef(source) + " is at now, run 'scrap update ";
    for (const std::string& other : updating) {
        hint += printableTypedEcho(other) + " ";
    }
    hint += printableName(name) + "'\n";
    return { .step = Project::ObtainStep::Fetch, .reason = std::move(reason), .note = {}, .hint = std::move(hint) };
}

/**
 * Whether @p error is that @p repository itself, rather than that of a
 * submodule, lacks the commit asked for.
 */
bool lacksTheCommit(const Store::GitStoreError& error, const std::string& repository)
{
    const auto* git = std::get_if<Git::GitError>(&error);
    const auto* lost = (git != nullptr) ? std::get_if<Git::CommitNotFound>(git) : nullptr;
    return (lost != nullptr) && (lost->repository == repository);
}

/**
 * The commit of @p source to use, or nothing when the repository has to be
 * asked for it.
 */
std::expected<std::optional<std::string>, Project::SourceNotObtained> commitToUse(const Project::GitSource& source,
                                                                                  const std::optional<std::string>& locked,
                                                                                  const DependencyOptions& options)
{
    if (options.locked && ! locked.has_value()) {
        return std::unexpected(notLocked());
    }
    std::optional<std::string> commit = source.point == Project::GitPointKind::Commit ? std::optional{ source.pointName } : locked;
    if (options.offline && ! commit.has_value()) {
        return std::unexpected(needsNetwork("the commit it names is not known"));
    }
    return commit;
}

/**
 * The commit of @p source, with its files in place, for @p request.
 */
std::expected<Project::StoredCommit, Project::SourceNotObtained> obtainCommit(const RuntimeEnvironment& env,
                                                                              const Project::Lockfile& lockfile,
                                                                              const Project::DependencyRequest& request,
                                                                              const Project::GitSource& source,
                                                                              const DependencyOptions& options)
{
    if (! env.scrapHome.has_value()) {
        return std::unexpected(nowhereToKeep());
    }
    const auto named = commitToUse(source, Project::lockedCommitOf(lockfile, request.name, source), options);
    if (! named.has_value()) {
        return std::unexpected(named.error());
    }
    if (options.offline) {
        const auto held = named->and_then([&](const std::string& commit) {
            return Store::heldGitCommit(*env.scrapHome, commit).transform([&](std::filesystem::path root) {
                return Project::StoredCommit{ .root = std::move(root), .commit = commit };
            });
        });
        if (! held.has_value()) {
            return std::unexpected(needsNetwork(NotHeld));
        }
        return *held;
    }
    const Store::GitStoreSource from{ .scrapHome = *env.scrapHome, .repository = source.repository, .searchPaths = env.systemSearchPaths };
    const auto failed = [&](const Store::GitStoreError& error) {
        return std::unexpected(describeGitFailure(error, source.repository));
    };
    std::optional<std::string> commit = *named;
    if (! commit.has_value()) {
        auto resolved = Store::resolveGitRef(from, refKindOf(source.point), source.pointName);
        if (! resolved.has_value()) {
            return failed(resolved.error());
        }
        commit = std::move(*resolved);
    }
    auto stored = Store::obtainGitCommit(from, *commit);
    const bool fromLockfile = (source.point != Project::GitPointKind::Commit) && named->has_value();
    if (fromLockfile && ! stored.has_value() && lacksTheCommit(stored.error(), source.repository)) {
        return std::unexpected(describeLostCommit(request.name, source, *commit, options.updating));
    }
    if (! stored.has_value()) {
        return failed(stored.error());
    }
    return Project::StoredCommit{ .root = std::move(*stored), .commit = std::move(*commit) };
}

}  // anonymous namespace

std::expected<Project::FetchedContent, Project::SourceNotObtained> obtainContent(const RuntimeEnvironment& env,
                                                                                 const Project::Lockfile& lockfile,
                                                                                 const Project::DependencyRequest& request,
                                                                                 const Project::RemoteSource& source)
{
    if (const auto* url = std::get_if<Project::UrlSource>(&source); url != nullptr) {
        return obtainArchive(env, lockfile, request, *url, DependencyOptions{}).transform([url](Project::UnpackedArchive archive) {
            return Project::FetchedContent{ Project::FetchedArchive{ .url = url->url, .sha256 = std::move(archive.sha256) } };
        });
    }
    const auto& git = std::get<Project::GitSource>(source);
    return obtainCommit(env, lockfile, request, git, DependencyOptions{}).transform([&git](Project::StoredCommit stored) {
        return Project::FetchedContent{ Project::FetchedCommit{ .source = git, .commit = std::move(stored.commit) } };
    });
}

Project::SourceObtainers sourceObtainersFor(const RuntimeEnvironment& env, const Project::Lockfile& lockfile, const DependencyOptions& options)
{
    return { .archive = [env, lockfile, options](const Project::DependencyRequest& request, const Project::UrlSource& source) {
        auto archive = obtainArchive(env, lockfile, request, source, options);
        if (archive.has_value() && ! source.sha256.has_value()) {
            std::cerr << missingHashWarning(request, source, archive->sha256);
        }
        return archive;
    }, .commit = [env, lockfile, options](const Project::DependencyRequest& request, const Project::GitSource& source) {
        return obtainCommit(env, lockfile, request, source, options);
    } };
}

}  // namespace scrap::Command
