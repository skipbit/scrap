#pragma once

#include "command/CommandResolver.h"
#include "command/ExternalCommandDescriber.h"

#include <memory>

namespace scrap::Command {

/**
 * @brief Resolver that discovers external commands from the filesystem.
 *
 * Scans RuntimeEnvironment::executableDirectory, then
 * "<RuntimeEnvironment::scrapHome>/bin", then
 * RuntimeEnvironment::systemSearchPaths for executables matching the scrap-*
 * naming pattern. Of those with the same name, the first found is the
 * command. Finding a command runs nothing: its entry asks the
 * ExternalCommandDescriber once the global help lists it.
 */
class ExternalCommandResolver : public CommandResolver {
public:
    /**
     * @brief Construct with what the entries ask for their descriptions.
     *
     * @param describer Asks an external command to describe itself; the entries share it.
     */
    explicit ExternalCommandResolver(std::shared_ptr<ExternalCommandDescriber> describer);

    /**
     * @brief Scan search paths for scrap-* executables and return entries.
     *
     * @param env Runtime environment naming the directories to scan.
     * @return CommandEntry list for discovered external commands, each name once.
     */
    [[nodiscard]] std::vector<CommandEntry> resolve(const RuntimeEnvironment& env) override;

private:
    std::shared_ptr<ExternalCommandDescriber> _describer;
};

}  // namespace scrap::Command
