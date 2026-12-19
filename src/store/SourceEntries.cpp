#include "store/SourceEntries.h"

#include "file/FileLock.h"
#include "file/WorkDirectory.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace scrap::Store {

SourceEntries::SourceEntries(const std::filesystem::path& scrapHome, const std::string_view kind)
    : _kind(kind)
    , _entries(scrapHome / "sources" / kind)
    , _work(scrapHome / "sources" / ".work")
{
}

std::filesystem::path SourceEntries::entry(const std::string& key) const
{
    return _entries / key;
}

bool SourceEntries::holds(const std::string& key) const
{
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::symlink_status(entry(key), ec));
}

std::expected<File::FileLock, StoreNotWritable> SourceEntries::lock(const std::string& key) const
{
    std::error_code ec;
    std::filesystem::create_directories(_entries, ec);
    if (ec) {
        return std::unexpected(StoreNotWritable{ .path = _entries, .code = ec });
    }
    const std::filesystem::path file = _entries / (key + ".lock");
    auto lock = File::FileLock::acquire(file);
    if (! lock.has_value()) {
        return std::unexpected(StoreNotWritable{ .path = file, .code = lock.error() });
    }
    return std::move(*lock);
}

std::expected<void, StoreNotWritable> SourceEntries::place(const std::filesystem::path& directory, const std::string& key) const
{
    std::error_code ec;
    std::filesystem::rename(directory, entry(key), ec);
    if (ec) {
        return std::unexpected(StoreNotWritable{ .path = entry(key), .code = ec });
    }
    return {};
}

std::expected<File::WorkDirectory, StoreNotWritable> SourceEntries::makeWork() const
{
    auto work = File::WorkDirectory::below(_work, _kind);
    if (! work.has_value()) {
        return std::unexpected(StoreNotWritable{ .path = std::move(work.error().path), .code = work.error().code });
    }
    return std::move(*work);
}

void SourceEntries::discardAbandonedWork() const
{
    File::discardAbandonedWork(_work, std::filesystem::file_time_type::clock::now());
}

}  // namespace scrap::Store
