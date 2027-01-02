#include "command/ExternalInvocation.h"

#include "command/CommandCatalog.h"
#include "command/CommandSource.h"
#include "command/ParseResult.h"

#include <optional>
#include <span>
#include <string>

namespace scrap::Command {

std::optional<CommandInvocation> externalInvocation(const CommandCatalog& catalog, std::span<const std::string> words)
{
    if (words.empty()) {
        return std::nullopt;
    }
    const auto found = catalog.match(words.first(1));
    if ((found.deepest == nullptr) || (found.deepest->source != CommandSource::External)) {
        return std::nullopt;
    }

    const auto arguments = words.subspan(1);
    CommandInvocation invocation;
    invocation.commandPath.push_back(words.front());
    invocation.options.trailing.assign(arguments.begin(), arguments.end());
    return invocation;
}

}  // namespace scrap::Command
