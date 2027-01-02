#include "command/ExternalCommandHandler.h"

#include "command/InvocationContext.h"
#include "command/ProjectDiagnostic.h"
#include "process/ProgramReplacement.h"

#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace scrap::Command {

ExternalCommandHandler::ExternalCommandHandler(std::filesystem::path executable)
    : _executable(std::move(executable))
{
}

int ExternalCommandHandler::execute(const InvocationContext& ctx)
{
    std::vector<std::string> arguments{ _executable.string() };
    arguments.insert(arguments.end(), ctx.options.trailing.begin(), ctx.options.trailing.end());

    std::cout.flush();
    std::cerr << renderExecutableNotStarted(_executable, Process::replaceProgram(arguments));
    return 1;
}

}  // namespace scrap::Command
