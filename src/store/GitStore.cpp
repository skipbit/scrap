#include "store/GitStore.h"

#include "git/GitFetch.h"
#include "store/SourceEntries.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace scrap::Store {

namespace {

Git::Remote remoteOf(const GitStoreSource& source, const std::filesystem::path& work)
{
    return { .repository = source.repository, .searchPaths = source.searchPaths, .workDirectory = work };
}

}  // anonymous namespace

std::expected<std::string, GitStoreError> resolveGitRef(const GitStoreSource& source, const Git::RefKind kind, const std::string& name)
{
    const SourceEntries entries{ source.scrapHome, "git" };
    entries.discardAbandonedWork();
    const auto work = entries.makeWork();
    if (! work.has_value()) {
        return std::unexpected(work.error());
    }
    return Git::resolveRef(remoteOf(source, work->path()), kind, name);
}

std::optional<std::filesystem::path> heldGitCommit(const std::filesystem::path& scrapHome, const std::string& commit)
{
    const SourceEntries entries{ scrapHome, "git" };
    return entries.holds(commit) ? std::optional{ entries.entry(commit) } : std::nullopt;
}

std::expected<std::filesystem::path, GitStoreError> obtainGitCommit(const GitStoreSource& source, const std::string& commit)
{
    const SourceEntries entries{ source.scrapHome, "git" };
    entries.discardAbandonedWork();
    if (entries.holds(commit)) {
        return entries.entry(commit);
    }
    const auto lock = entries.lock(commit);
    if (! lock.has_value()) {
        return std::unexpected(lock.error());
    }
    if (entries.holds(commit)) {
        return entries.entry(commit);
    }
    const auto work = entries.makeWork();
    if (! work.has_value()) {
        return std::unexpected(work.error());
    }
    const std::filesystem::path files = work->path() / "files";
    std::error_code ec;
    std::filesystem::create_directory(files, ec);
    if (ec) {
        return std::unexpected(StoreNotWritable{ .path = files, .code = ec });
    }
    if (auto placed = Git::placeCommit(remoteOf(source, work->path()), commit, files); ! placed.has_value()) {
        return std::unexpected(std::move(placed.error()));
    }
    if (auto placed = entries.place(files, commit); ! placed.has_value()) {
        return std::unexpected(std::move(placed.error()));
    }
    return entries.entry(commit);
}

}  // namespace scrap::Store
