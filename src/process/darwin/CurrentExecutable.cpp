#include "process/CurrentExecutable.h"

#include <cstdint>
#include <filesystem>
#include <mach-o/dyld.h>
#include <optional>
#include <string>
#include <system_error>

namespace scrap::Process {

std::optional<std::filesystem::path> currentExecutable()
{
    std::uint32_t size = 0;
    // Without room for the path, the call only tells the size it needs.
    ::_NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (::_NSGetExecutablePath(path.data(), &size) != 0) {
        return std::nullopt;
    }
    std::error_code ec;
    std::filesystem::path executable = std::filesystem::canonical(path.c_str(), ec);
    if (ec) {
        return std::nullopt;
    }
    return executable;
}

}  // namespace scrap::Process
