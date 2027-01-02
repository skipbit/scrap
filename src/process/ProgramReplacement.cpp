#include "process/ProgramReplacement.h"

#include <cerrno>
#include <cstdio>
#include <string>
#include <system_error>
#include <tuple>
#include <unistd.h>
#include <vector>

namespace scrap::Process {

std::error_code replaceProgram(const std::vector<std::string>& arguments)
{
    if (arguments.empty()) {
        return std::make_error_code(std::errc::invalid_argument);
    }

    std::vector<std::string> owned = arguments;
    std::vector<char*> argv;
    argv.reserve(owned.size() + 1);
    for (std::string& argument : owned) {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);

    std::ignore = std::fflush(nullptr);
    ::execv(argv.front(), argv.data());
    return { errno, std::generic_category() };
}

}  // namespace scrap::Process
