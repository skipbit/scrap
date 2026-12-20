#include "command/DependencyOptions.h"

#include "command/ParsedOptions.h"

namespace scrap::Command {

DependencyOptions requestedDependencyOptions(const ParsedOptions& options)
{
    return { .locked = isGiven(options, LockedOption), .offline = isGiven(options, OfflineOption), .updating = {} };
}

}  // namespace scrap::Command
