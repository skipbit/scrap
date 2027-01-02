#include "command/mold/MoldCheckCommandHandler.h"

#include "command/InvocationContext.h"
#include "command/ParsedOptions.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "command/mold/MoldCheckText.h"
#include "mold/MoldCheck.h"
#include "project/ManifestError.h"

#include <filesystem>
#include <iostream>
#include <system_error>

namespace scrap::Command {

namespace {

/**
 * Check the mold or the channel at @p path.
 */
Mold::MoldCheckResult checkAt(const std::filesystem::path& path)
{
    std::error_code ec;
    return std::filesystem::is_directory(path, ec) ? Mold::checkChannel(path) : Mold::checkMold(path);
}

/**
 * Name the files of @p result from @p directory, as the path they were asked
 * for by was.
 */
void nameFrom(const std::filesystem::path& directory, Mold::MoldCheckResult& result)
{
    for (Project::ManifestError& error : result.errors) {
        error.file = error.file.lexically_relative(directory);
    }
}

}  // anonymous namespace

int MoldCheckCommandHandler::execute(const InvocationContext& ctx)
{
    const std::filesystem::path typed = ctx.options.positional.empty() ? "." : ctx.options.positional.front();
    if (typed.empty()) {
        std::cerr << renderEmptyPathArgumentError();
        return 1;
    }
    const std::filesystem::path& directory = ctx.env->workingDirectory;
    Mold::MoldCheckResult result = checkAt((directory / typed).lexically_normal());
    if (typed.is_relative()) {
        nameFrom(directory, result);
    }
    if (isGiven(ctx.options, JsonOption)) {
        std::cout << renderMoldCheckAsJson(result);
    } else {
        std::cerr << renderMoldCheck(result);
    }
    return result.errors.empty() ? 0 : 1;
}

}  // namespace scrap::Command
