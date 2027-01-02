#pragma once

#include "command/ParsedOptions.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace scrap::Command {

struct CommandInvocation {
    std::vector<std::string> commandPath;  ///< Names of the command and the commands above it, outermost first.
    ParsedOptions options;
};

/**
 * A command line the commands cannot take.
 */
struct ParseFailure {
    std::string message;
};

enum class ParseDirectiveKind : std::uint8_t {
    HelpRequested,
    VersionRequested
};

struct ParseDirective {
    ParseDirectiveKind kind = ParseDirectiveKind::HelpRequested;
    std::vector<std::string> target;  ///< Words naming the command to show; none for the global help.
    /// What is wrong with the arguments beside the target, which name no command; unset when there are none.
    std::optional<ParseFailure> unexpected = std::nullopt;
};

/**
 * A fault in the parser or in the commands it was given, not in the command line.
 */
struct ParserFault {
    std::string message;
};

using ParseInterruption = std::variant<ParseDirective, ParseFailure, ParserFault>;

using ParseResult = std::expected<CommandInvocation, ParseInterruption>;

}  // namespace scrap::Command
