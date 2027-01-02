#include "command/ExternalCommandResolver.h"

#include "command/CommandEntry.h"
#include "command/CommandSource.h"
#include "command/ExternalCommandDescriber.h"
#include "command/ExternalCommandHandler.h"
#include "command/ParsedOptions.h"
#include "command/RuntimeEnvironment.h"
#include "process/ExecutableFile.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Command {

namespace {

constexpr std::string_view ExternalPrefix = "scrap-";

/**
 * Check if a directory entry is an executable scrap-* command.
 */
bool isScrapExecutable(const std::filesystem::directory_entry& entry)
{
    return entry.path().filename().string().starts_with(ExternalPrefix) && Process::isExecutableFile(entry.path());
}

/**
 * Extract the command name from a scrap-* filename.
 */
std::string commandNameFrom(const std::filesystem::path& path)
{
    return path.filename().string().substr(ExternalPrefix.size());
}

/**
 * Build the CommandEntry of the command found at @p executablePath, which asks
 * @p describer for its description.
 */
CommandEntry buildEntry(const std::filesystem::path& executablePath, const std::shared_ptr<ExternalCommandDescriber>& describer)
{
    CommandEntry entry;
    entry.spec.name = commandNameFrom(executablePath);
    entry.spec.category = "External Commands";
    entry.askDescription = [describer, executablePath] {
        return describer->describe(executablePath).value_or("");
    };
    entry.source = CommandSource::External;
    entry.location = executablePath;
    entry.createHandler = [executablePath](const ParsedOptions&) {
        return std::make_unique<ExternalCommandHandler>(executablePath);
    };
    return entry;
}

/**
 * @p directory spelled so that two spellings of one directory compare equal:
 * normalized, without a trailing separator.
 */
std::filesystem::path comparableDirectory(const std::filesystem::path& directory)
{
    std::filesystem::path normal = directory.lexically_normal();
    if ((! normal.has_filename()) && (normal != normal.root_path())) {
        normal = normal.parent_path();
    }
    return normal;
}

/**
 * Where external commands are looked for, in order: beside scrap itself, where
 * those released with it are, the directory below SCRAP_HOME that commands are
 * installed into, then PATH. A directory listed again is left out.
 */
std::vector<std::filesystem::path> commandSearchPaths(const RuntimeEnvironment& env)
{
    std::vector<std::filesystem::path> candidates;
    if (env.executableDirectory.has_value()) {
        candidates.push_back(*env.executableDirectory);
    }
    if (env.scrapHome.has_value()) {
        candidates.push_back(*env.scrapHome / "bin");
    }
    candidates.insert(candidates.end(), env.systemSearchPaths.begin(), env.systemSearchPaths.end());

    std::vector<std::filesystem::path> paths;
    for (const std::filesystem::path& candidate : candidates) {
        std::filesystem::path directory = comparableDirectory(candidate);
        if (! std::ranges::contains(paths, directory)) {
            paths.push_back(std::move(directory));
        }
    }
    return paths;
}

/**
 * Whether @p entries hold a command of the name of @p executable.
 */
bool holdsNameOf(const std::vector<CommandEntry>& entries, const std::filesystem::path& executable)
{
    return std::ranges::contains(entries, commandNameFrom(executable), [](const CommandEntry& entry) {
        return entry.spec.name;
    });
}

}  // anonymous namespace

/**
 * Construct with the ExternalCommandDescriber the entries ask.
 */
ExternalCommandResolver::ExternalCommandResolver(std::shared_ptr<ExternalCommandDescriber> describer)
    : _describer(std::move(describer))
{
}

/**
 * Scan the command search paths for scrap-* executables and build CommandEntry list.
 */
std::vector<CommandEntry> ExternalCommandResolver::resolve(const RuntimeEnvironment& env)
{
    std::vector<CommandEntry> entries;

    for (const auto& searchPath : commandSearchPaths(env)) {
        std::error_code ec;
        if ((! std::filesystem::is_directory(searchPath, ec)) || ec) {
            continue;
        }
        for (std::filesystem::directory_iterator it(searchPath, ec), end; (! ec) && (it != end); it.increment(ec)) {
            if (isScrapExecutable(*it) && (! holdsNameOf(entries, it->path()))) {
                entries.push_back(buildEntry(it->path(), _describer));
            }
        }
    }

    return entries;
}

}  // namespace scrap::Command
