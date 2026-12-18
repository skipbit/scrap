#include "command/UrlStoreText.h"

#include "command/FetchFailureHint.h"
#include "fetch/FetchErrorText.h"
#include "fetch/UrlFetch.h"
#include "project/DependencyGraph.h"
#include "store/UrlStore.h"

#include <string>
#include <variant>

namespace scrap::Command {

namespace {

Project::ArchiveNotObtained describe(const Store::UrlNotFetched& error)
{
    const bool unwritten = std::holds_alternative<Fetch::CannotWriteDestination>(error.error);
    return { .step = unwritten ? Project::ObtainStep::Store : Project::ObtainStep::Fetch, .reason = Fetch::describeFetchError(error.error), .hint = hintForFetchError(error.error) };
}

Project::ArchiveNotObtained describe(const Store::UrlHashMismatch& error)
{
    return { .step = Project::ObtainStep::Fetch,
             .reason = "its archive has the SHA-256 " + error.actual + ", not " + error.expected,
             .hint = "hint: check that sha256 names the archive the URL serves\n" };
}

Project::ArchiveNotObtained describe(const Store::UrlNotUnpacked& error)
{
    if (error.failure.code) {
        return { .step = Project::ObtainStep::Store, .reason = error.failure.reason, .hint = hintForWriteFailure(error.failure.code) };
    }
    if (error.failure.sizeLimit.has_value()) {
        return { .step = Project::ObtainStep::Fetch, .reason = error.failure.reason, .hint = "hint: point url at an archive that unpacks to " + std::to_string(*error.failure.sizeLimit) + " bytes or less\n" };
    }
    return { .step = Project::ObtainStep::Fetch, .reason = error.failure.reason, .hint = "hint: point url at a .tar.xz or .tar.gz archive\n" };
}

Project::ArchiveNotObtained describe(const Store::StoreNotWritable& error)
{
    return { .step = Project::ObtainStep::Store, .reason = "cannot write '" + error.path.string() + "': " + error.code.message(), .hint = hintForWriteFailure(error.code) };
}

}  // anonymous namespace

Project::ArchiveNotObtained describeStoreFailure(const Store::UrlStoreError& error)
{
    return std::visit(
        [](const auto& each) {
        return describe(each);
    },
        error);
}

}  // namespace scrap::Command
