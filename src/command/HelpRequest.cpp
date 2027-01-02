#include "command/HelpRequest.h"

#include "build/Parallelism.h"
#include "command/CommandCatalog.h"
#include "command/CommandDispatch.h"
#include "command/CommandEntry.h"
#include "command/CommandPath.h"
#include "command/CommandSpec.h"
#include "command/DescriptionRequest.h"
#include "command/ExitCode.h"
#include "command/ExternalInvocation.h"
#include "command/HelpRenderer.h"
#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"

#include <cstddef>
#include <iostream>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * Report that @p target names no command, pointing at the help of the
 * deepest command @p found along it, or at the global help when no word
 * names a command.
 */
int reportUnknown(std::span<const std::string> target, const CommandCatalog::PathMatch& found)
{
    // The name is quoted so that an empty one still reads as a name.
    std::cerr << "error: unknown command '" << printableText(typedPath(target)) << "'\n";
    if (found.deepest == nullptr) {
        std::cerr << "hint: run 'scrap --help' to list the commands\n";
    } else if (found.deepest->subcommands.empty()) {
        std::cerr << "hint: run 'scrap " << printableText(typedPath(target.first(found.depth))) << " --help' for its usage\n";
    } else {
        std::cerr << "hint: run 'scrap " << printableText(typedPath(target.first(found.depth))) << " --help' to list its commands\n";
    }
    return UsageErrorExitCode;
}

/**
 * The specs of @p entries as help shows them, asking at the same time for
 * the descriptions they do not hold.
 */
std::vector<CommandSpec> describedSpecs(std::span<const CommandEntry> entries)
{
    std::vector<CommandSpec> specs;
    specs.reserve(entries.size());
    std::vector<std::size_t> asked;
    std::vector<CommandEntry::DescriptionSource> sources;
    for (const auto& entry : entries) {
        if (entry.askDescription) {
            asked.push_back(specs.size());
            sources.push_back(entry.askDescription);
        }
        specs.push_back(CommandCatalog::specOf(entry));
    }

    std::vector<std::string> descriptions = askDescriptions(sources, sourcesAskedAtOnce(Build::availableParallelism()));
    for (std::size_t index = 0; index < asked.size(); ++index) {
        specs[asked[index]].description = std::move(descriptions[index]);
    }
    return specs;
}

/**
 * The commands of @p catalog as the global help lists them.
 */
std::vector<HelpEntry> helpEntries(const CommandCatalog& catalog)
{
    const std::span<const CommandEntry> entries = catalog.entries();
    std::vector<CommandSpec> specs = describedSpecs(entries);
    std::vector<HelpEntry> result;
    result.reserve(specs.size());
    for (std::size_t index = 0; index < specs.size(); ++index) {
        result.push_back(HelpEntry{ .spec = std::move(specs[index]), .source = entries[index].source });
    }
    return result;
}

/**
 * The words that ask the command @p target names for its help.
 */
std::vector<std::string> withHelpOption(std::span<const std::string> target)
{
    std::vector<std::string> words(target.begin(), target.end());
    words.emplace_back("--help");
    return words;
}

}  // namespace

int showHelp(const HelpRenderer& renderer, const CommandCatalog& catalog, const RuntimeEnvironment& env, std::span<const std::string> target)
{
    if (target.empty()) {
        std::cout << renderer.renderGlobal(helpEntries(catalog));
        return 0;
    }
    if (const auto external = externalInvocation(catalog, withHelpOption(target))) {
        return dispatch(catalog, env, *external);
    }
    const auto found = catalog.match(target);
    if (found.depth != target.size()) {
        return reportUnknown(target, found);
    }
    std::cout << renderer.renderCommand(typedPath(target), CommandCatalog::specOf(*found.deepest));
    return 0;
}

}  // namespace scrap::Command
