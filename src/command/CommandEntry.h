#pragma once

#include "command/CommandHandler.h"
#include "command/CommandSource.h"
#include "command/CommandSpec.h"
#include "command/ParsedOptions.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace scrap::Command {

struct CommandEntry {
    CommandSpec spec;
    using DescriptionSource = std::function<std::string()>;
    /// Gives a top-level command's description when the global help lists it; unset when the spec holds it.
    /// Help may call it on another thread, at the same time as those of other entries.
    DescriptionSource askDescription;
    CommandSource source = CommandSource::Builtin;
    std::filesystem::path location;  ///< Where an external command was found; empty for the others.
    using HandlerFactory = std::function<std::unique_ptr<CommandHandler>(const ParsedOptions&)>;
    HandlerFactory createHandler;
    std::vector<CommandEntry> subcommands;
};

}  // namespace scrap::Command
