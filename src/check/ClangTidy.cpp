#include "check/ClangTidy.h"

#include "tool/ExternalTool.h"
#include "toolchain/CommandArgument.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace scrap::Check {

namespace {

/// What clang-tidy writes, asked for its checks, when it enables none.
constexpr std::string_view NoChecksLine = "No checks enabled.";

/// What a failed run of the tool wrote, or nothing when it did not run.
std::string_view outputOf(const Tool::ToolFailure& failure)
{
    if (const auto* failed = std::get_if<Tool::ToolFailed>(&failure)) {
        return failed->output;
    }
    return {};
}

/**
 * The command line that runs @p tool on @p file.
 *
 * --checks adds to the checks of .clang-tidy, so -* comes first to put
 * @p checks in their place.
 */
std::vector<std::string> commandFor(const Tool::ExternalTool& tool,
                                    const std::filesystem::path& databaseDirectory,
                                    const std::filesystem::path& file,
                                    const std::optional<std::string>& checks)
{
    std::vector<std::string> arguments{ tool.program.string(), "--quiet", "-p=" + databaseDirectory.string() };
    if (checks.has_value()) {
        arguments.push_back("--checks=-*," + *checks);
    }
    arguments.push_back(Toolchain::pathAsArgument(file).string());
    return arguments;
}

}  // anonymous namespace

std::expected<std::string, Tool::ToolFailure> analyzeFile(const Tool::ExternalTool& tool,
                                                          const std::filesystem::path& projectRoot,
                                                          const std::filesystem::path& databaseDirectory,
                                                          const std::filesystem::path& file,
                                                          const std::optional<std::string>& checks)
{
    return Tool::runTool(commandFor(tool, databaseDirectory, file, checks), projectRoot);
}

bool enablesNoChecks(const Tool::ExternalTool& tool,
                     const std::filesystem::path& projectRoot,
                     const std::filesystem::path& databaseDirectory,
                     const std::filesystem::path& file)
{
    const std::vector<std::string> command{ tool.program.string(),
                                            "--list-checks",
                                            "-p=" + databaseDirectory.string(),
                                            Toolchain::pathAsArgument(file).string() };
    const auto listed = Tool::runTool(command, projectRoot);
    const std::string_view output = listed.has_value() ? std::string_view{ *listed } : outputOf(listed.error());
    return output.find(NoChecksLine) != std::string_view::npos;
}

}  // namespace scrap::Check
