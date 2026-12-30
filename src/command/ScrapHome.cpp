#include "command/ScrapHome.h"

#include "command/Diagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolchainDiagnostic.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>

namespace scrap::Command {

std::expected<std::filesystem::path, Diagnostic> requireScrapHome(const RuntimeEnvironment& env)
{
    if (! env.scrapHome.has_value()) {
        return std::unexpected(describeNoScrapHome());
    }
    return *env.scrapHome;
}

}  // namespace scrap::Command
