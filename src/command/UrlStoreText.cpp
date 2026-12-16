#include "command/UrlStoreText.h"

#include "command/FetchFailureHint.h"
#include "fetch/FetchErrorText.h"
#include "project/DependencyGraph.h"
#include "store/UrlStore.h"

#include <string>
#include <variant>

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
    if (error.failure.sizeLimit.has_value()) {
        return { .reason = error.failure.reason, .hint = "hint: point url at an archive that unpacks to " + std::to_string(*error.failure.sizeLimit) + " bytes or less\n" };
    }
    return { .reason = error.failure.reason, .hint = "hint: point url at a .tar.xz or .tar.gz archive\n" };
}

Project::ArchiveNotObtained describe(const Store::StoreNotWritable& error)
{
    return { .reason = "cannot write '" + error.path.string() + "': " + error.code.message(), .hint = hintForWriteFailure(error.code) };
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
