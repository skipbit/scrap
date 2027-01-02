#include "command/CommandDispatch.h"

#include "command/CommandCatalog.h"
#include "command/CommandPath.h"
#include "command/InvocationContext.h"
#include "command/ParseResult.h"
#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"

#include <iostream>

namespace scrap::Command {

int dispatch(const CommandCatalog& catalog, const RuntimeEnvironment& env, const CommandInvocation& invocation)
{
    const auto found = catalog.match(invocation.commandPath);
    if ((found.deepest == nullptr) || (found.depth != invocation.commandPath.size())) {
        std::cerr << "Internal error: command not found after parsing: " << printableText(typedPath(invocation.commandPath)) << "\n";
        return 1;
    }
    auto handler = found.deepest->createHandler(invocation.options);
    if (handler == nullptr) {
        std::cerr << "Command '" << printableText(typedPath(invocation.commandPath)) << "' is not available yet.\n";
        std::cerr << "Run 'scrap --help' for usage information.\n";
        return 1;
    }
    const InvocationContext ctx{ invocation.options, &env, &catalog };
    return handler->execute(ctx);
}

}  // namespace scrap::Command
