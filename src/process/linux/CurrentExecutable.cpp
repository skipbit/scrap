#include "process/CurrentExecutable.h"

#include <filesystem>
#include <optional>
#include <system_error>

namespace scrap::Process {

std::optional<std::filesystem::path> currentExecutable()
{
    std::error_code ec;
    std::filesystem::path executable = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec) {
        return std::nullopt;
    }
    return executable;
}

}  // namespace scrap::Process
