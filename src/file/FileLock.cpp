#include "file/FileLock.h"

#include "file/PosixFile.h"

#include <cerrno>
#include <expected>  // IWYU pragma: keep
#include <fcntl.h>
#include <filesystem>
#include <sys/file.h>
#include <sys/types.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace scrap::File {

namespace {

constexpr mode_t ReadableByEveryone = 0644;

}  // anonymous namespace

std::expected<FileLock, std::error_code> FileLock::acquire(const std::filesystem::path& file)
{
    const int descriptor = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, ReadableByEveryone);
    if (descriptor < 0) {
        return std::unexpected(lastFailure());
    }
    FileLock lock{ descriptor };
    while (::flock(descriptor, LOCK_EX) != 0) {
        if (errno != EINTR) {
            return std::unexpected(lastFailure());
        }
    }
    return lock;
}

FileLock::FileLock(const int descriptor)
    : _descriptor{ descriptor }
{
}

FileLock::FileLock(FileLock&& other) noexcept
    : _descriptor{ std::exchange(other._descriptor, -1) }
{
}

FileLock::~FileLock()
{
    if (_descriptor >= 0) {
        ::close(_descriptor);
    }
}

}  // namespace scrap::File
