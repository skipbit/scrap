#include "command/DependencyFetch.h"

#include "command/FetchFailureHint.h"
#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"
#include "digest/DigestText.h"
#include "fetch/CertificateBundle.h"
#include "fetch/FetchErrorText.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "store/UrlStore.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

Project::ArchiveNotObtained describe(const Store::UrlNotFetched& error)
{
    return { .reason = Fetch::describeFetchError(error.error), .hint = hintForFetchError(error.error) };
}

Project::ArchiveNotObtained describe(const Store::UrlHashMismatch& error)
{
    return { .reason = "its archive has the SHA-256 " + error.actual + ", not " + error.expected,
             .hint = "hint: check that sha256 names the archive the URL serves\n" };
}

Project::ArchiveNotObtained describe(const Store::UrlNotUnpacked& error)
{
    if (error.failure.code) {
        return { .reason = error.failure.reason, .hint = hintForWriteFailure(error.failure.code) };
    }
    return { .reason = error.failure.reason, .hint = "hint: point url at a .tar.xz or .tar.gz archive\n" };
}

Project::ArchiveNotObtained describe(const Store::StoreNotWritable& error)
{
    return { .reason = "cannot write '" + error.path.string() + "': " + error.code.message(), .hint = hintForWriteFailure(error.code) };
}

/**
 * That the archive is not the one scrap.lock fixes, and how to take the one
 * the URL now serves.
 */
Project::ArchiveNotObtained describeLocked(const Store::UrlHashMismatch& error)
{
    std::string reason = "its archive has the SHA-256 " + error.actual + ", not " + error.expected + " as ";
    reason += Project::LockfileName;
    reason += " fixes it";
    std::string hint = "hint: if the archive at the URL is meant to change, remove the dependency from ";
    hint += Project::LockfileName;
    hint += " and run the command again\n";
    return { .reason = std::move(reason), .hint = std::move(hint) };
}

/**
 * The SHA-256, in hexadecimal, that @p dependencies fix for the archive
 * @p request asks for from @p source, if any.
 */
std::optional<std::string> lockedHash(const std::vector<Project::LockedDependency>& dependencies,
                                      const Project::DependencyRequest& request,
                                      const Project::UrlSource& source)
{
    const auto locked = std::ranges::find(dependencies, request.name, &Project::LockedDependency::name);
    if (locked == dependencies.end()) {
        return std::nullopt;
    }
    const auto* url = std::get_if<Project::LockedUrl>(&locked->source);
    if (url == nullptr || url->url != source.url) {
        return std::nullopt;
    }
    return url->hash.substr(Digest::Sha256Prefix.size());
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

}  // anonymous namespace

Project::ArchiveObtainer archiveObtainerFor(const RuntimeEnvironment& env, const Project::Lockfile& lockfile)
{
    return [scrapHome = env.scrapHome, certificateFile = env.certificateFile, locked = lockfile.dependencies](
               const Project::DependencyRequest& request,
               const Project::UrlSource& source) -> std::expected<Project::UnpackedArchive, Project::ArchiveNotObtained> {
        if (! scrapHome.has_value()) {
            return std::unexpected(Project::ArchiveNotObtained{ .reason = "SCRAP_HOME and HOME are both unset, so there is nowhere to keep it",
                                                                .hint = "hint: set SCRAP_HOME to the directory to keep it in, and run the command again\n" });
        }
        const std::optional<std::string> pinned = source.sha256.has_value() ? std::nullopt : lockedHash(locked, request, source);
        const auto stored = Store::obtainUrl(Store::UrlStoreRequest{ .scrapHome = *scrapHome,
                                                                     .url = source.url,
                                                                     .sha256 = source.sha256.has_value() ? source.sha256 : pinned,
                                                                     .certificateBundle = Fetch::findCertificateBundle(certificateFile, Fetch::knownCertificateBundles()) });
        if (const auto* mismatch = stored.has_value() ? nullptr : std::get_if<Store::UrlHashMismatch>(&stored.error()); mismatch != nullptr && pinned.has_value()) {
            return std::unexpected(describeLocked(*mismatch));
        }
        if (! stored.has_value()) {
            return std::unexpected(std::visit(
                [](const auto& each) {
                return describe(each);
            },
                stored.error()));
        }
        if (! source.sha256.has_value()) {
            std::cerr << missingHashWarning(request, source, stored->sha256);
        }
        return Project::UnpackedArchive{ .root = Store::dependencyRoot(stored->directory), .sha256 = stored->sha256 };
    };
}

}  // namespace scrap::Command
