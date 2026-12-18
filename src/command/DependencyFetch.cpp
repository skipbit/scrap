#include "command/DependencyFetch.h"

#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"
#include "command/UrlStoreText.h"
#include "fetch/CertificateBundle.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "store/UrlStore.h"

#include <expected>  // IWYU pragma: keep
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <variant>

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

}  // anonymous namespace

Project::ArchiveObtainer archiveObtainerFor(const RuntimeEnvironment& env, const Project::Lockfile& lockfile)
{
    return [scrapHome = env.scrapHome, certificateFile = env.certificateFile, locked = lockfile](
               const Project::DependencyRequest& request,
               const Project::UrlSource& source) -> std::expected<Project::UnpackedArchive, Project::SourceNotObtained> {
        if (! scrapHome.has_value()) {
            return std::unexpected(Project::SourceNotObtained{ .step = Project::ObtainStep::Store,
                                                               .reason = "SCRAP_HOME and HOME are both unset, so there is nowhere to keep it",
                                                               .note = {},
                                                               .hint = "hint: set SCRAP_HOME to the directory to keep it in, and run the command again\n" });
        }
        std::optional<std::string> expectedSha256 = source.sha256;
        bool fromLockfile = false;
        if (! expectedSha256.has_value()) {
            expectedSha256 = Project::lockedSha256Of(locked, request.name, source.url);
            fromLockfile = expectedSha256.has_value();
        }
        const auto stored = Store::obtainUrl(Store::UrlStoreRequest{ .scrapHome = *scrapHome,
                                                                     .url = source.url,
                                                                     .sha256 = expectedSha256,
                                                                     .certificateBundle = Fetch::findCertificateBundle(certificateFile, Fetch::knownCertificateBundles()) });
        if (fromLockfile && ! stored.has_value()) {
            if (const auto* mismatch = std::get_if<Store::UrlHashMismatch>(&stored.error()); mismatch != nullptr) {
                return std::unexpected(describeLocked(*mismatch));
            }
        }
        if (! stored.has_value()) {
            return std::unexpected(describeStoreFailure(stored.error()));
        }
        if (! source.sha256.has_value()) {
            std::cerr << missingHashWarning(request, source, stored->sha256);
        }
        return Project::UnpackedArchive{ .root = Store::dependencyRoot(stored->directory), .sha256 = stored->sha256 };
    };
}

}  // namespace scrap::Command
