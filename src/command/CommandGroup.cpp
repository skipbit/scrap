#include "command/CommandGroup.h"

#include "command/CommandEntry.h"
#include "command/CommandHandler.h"
#include "command/CommandSource.h"
#include "command/ExitCode.h"
#include "command/InvocationContext.h"
#include "command/ParsedOptions.h"

#include <iostream>
#include <memory>
#include <string>
#include <utility>

namespace scrap::Command {

namespace {

/**
 * Handler for a group of commands typed without one of its commands.
 */
class CommandGroupHandler : public CommandHandler {
public:
    /**
     * Construct with the name of the group.
     */
    explicit CommandGroupHandler(std::string groupName)
        : _groupName(std::move(groupName))
    {
    }

    /**
     * Say that the group needs one of its commands and where they are
     * listed, and fail as a command line the commands cannot take.
     */
    int execute([[maybe_unused]] const InvocationContext& ctx) override
    {
        std::cerr << "error: 'scrap " << _groupName << "' needs a command\n"
                  << "hint: run 'scrap " << _groupName << " --help' to list its commands\n";
        return UsageErrorExitCode;
    }

private:
    std::string _groupName;
};

}  // anonymous namespace

CommandEntry makeCommandGroup(const std::string& name, const std::string& description, const std::string& category)
{
    CommandEntry entry;
    entry.spec.name = name;
    entry.spec.description = description;
    entry.spec.category = category;
    entry.source = CommandSource::Builtin;
    entry.createHandler = [name](const ParsedOptions&) -> std::unique_ptr<CommandHandler> {
        return std::make_unique<CommandGroupHandler>(name);
    };
    return entry;
}

}  // namespace scrap::Command
