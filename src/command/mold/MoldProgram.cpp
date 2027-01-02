#include "command/mold/MoldProgram.h"

#include "command/Application.h"
#include "command/CommandEntry.h"
#include "command/CommandGroup.h"
#include "command/CommandHandler.h"
#include "command/CommandResolver.h"
#include "command/CommandSource.h"
#include "command/DefaultHelpRenderer.h"
#include "command/DefaultVersionRenderer.h"
#include "command/FlagOption.h"
#include "command/MetadataProtocol.h"
#include "command/OptionSchema.h"
#include "command/ParsedOptions.h"
#include "command/RuntimeEnvironment.h"
#include "command/driver/CLI11ParserAdapter.h"
#include "command/mold/MoldCheckCommandHandler.h"
#include "shared/constants/version.h"

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Command {

namespace {

constexpr const char* GroupName = "mold";
constexpr const char* GroupDescription = "Check the molds of a channel";

/**
 * Create the entry for "mold check".
 */
CommandEntry makeCheckEntry()
{
    CommandEntry entry;
    entry.spec.name = "check";
    entry.spec.description = "Check a mold, or every mold of a channel";
    entry.spec.options.named.push_back(flagOption(JsonOption, "Write the result to standard output as JSON"));
    entry.spec.options.positional.push_back(PositionalDef{
        .name = "path",
        .description = "A mold.toml, or the directory of a channel, which holds <name>/<version>/mold.toml (default: the current directory)",
        .required = false });
    entry.source = CommandSource::Builtin;
    entry.createHandler = [](const ParsedOptions&) -> std::unique_ptr<CommandHandler> {
        return std::make_unique<MoldCheckCommandHandler>();
    };
    return entry;
}

/**
 * Gives the group of the commands of scrap-mold.
 */
class MoldCommandResolver : public CommandResolver {
public:
    std::vector<CommandEntry> resolve([[maybe_unused]] const RuntimeEnvironment& env) override
    {
        CommandEntry group = makeCommandGroup(GroupName, GroupDescription, {});
        group.subcommands.push_back(makeCheckEntry());
        std::vector<CommandEntry> entries;
        entries.push_back(std::move(group));
        return entries;
    }
};

/**
 * The version banner of scrap with the name of this program in place of the
 * first word.
 */
std::string versionBanner()
{
    const std::string banner = scrap::version();
    return "scrap-mold" + banner.substr(std::min(banner.find(' '), banner.size()));
}

}  // anonymous namespace

int runMoldProgram(const std::span<const char* const> argv, const RuntimeEnvironment& env)
{
    const auto arguments = argv.subspan(std::min<std::size_t>(argv.size(), 1));
    const std::string_view only = (arguments.size() == 1) ? arguments.front() : std::string_view{};
    if (only == "--version") {
        std::cout << versionBanner() << "\n";
        return 0;
    }
    if (only == MetadataProtocolFlag) {
        std::cout << GroupDescription << "\n";
        return 0;
    }

    std::vector<const char*> words{ "scrap", GroupName };
    words.insert(words.end(), arguments.begin(), arguments.end());
    Application app(std::make_unique<CLI11ParserAdapter>(), std::make_unique<DefaultHelpRenderer>(), std::make_unique<DefaultVersionRenderer>());
    app.addResolver(std::make_unique<MoldCommandResolver>());
    return app.run(words, env);
}

}  // namespace scrap::Command
