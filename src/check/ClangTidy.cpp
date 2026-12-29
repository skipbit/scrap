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
 * The command line that runs @p tool on @p file with @p mode, --quiet to
 * analyze it or --list-checks to ask for its checks. Both are built here so
 * the question reads the configuration the analysis reads.
 *
 * --checks adds to the checks of .clang-tidy, so -* comes first to put
 * @p checks in their place.
 */
std::vector<std::string> commandFor(const Tool::ExternalTool& tool,
                                    const std::string_view mode,
                                    const std::filesystem::path& databaseDirectory,
                                    const std::filesystem::path& file,
                                    const std::optional<std::string>& checks)
{
    std::vector<std::string> arguments{ tool.program.string(), std::string{ mode }, "-p=" + databaseDirectory.string() };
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
                                                          const std::optional<std::string>& checks,
                                                          const std::vector<std::string>& variables)
{
    return Tool::runTool(commandFor(tool, "--quiet", databaseDirectory, file, checks), projectRoot, variables);
}

bool enablesNoChecks(const Tool::ExternalTool& tool,
                     const std::filesystem::path& projectRoot,
                     const std::filesystem::path& databaseDirectory,
                     const std::filesystem::path& file)
{
    const auto listed = Tool::runTool(commandFor(tool, "--list-checks", databaseDirectory, file, std::nullopt), projectRoot);
    const std::string_view output = listed.has_value() ? std::string_view{ *listed } : outputOf(listed.error());
    return output.find(NoChecksLine) != std::string_view::npos;
}

}  // namespace scrap::Check
