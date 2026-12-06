#pragma once

#include "command/CommandResolver.h"
#include "command/ExternalMetadataProvider.h"

#include <memory>

namespace scrap::Command {

/**
 * @brief Resolver that discovers external commands from the filesystem.
 *
 * Scans "<RuntimeEnvironment::scrapHome>/bin", then
 * RuntimeEnvironment::systemSearchPaths, each directory once, for executables
 * matching the scrap-* naming pattern and builds CommandEntry trees
 * with metadata fetched from ExternalMetadataProvider.
 */
class ExternalCommandResolver : public CommandResolver {
public:
    /**
     * @brief Construct with a metadata provider for fetching command info.
     *
     * @param metadataProvider Provider that fetches metadata from external executables.
     */
    explicit ExternalCommandResolver(std::unique_ptr<ExternalMetadataProvider> metadataProvider);

    /**
     * @brief Scan search paths for scrap-* executables and return entries.
     *
     * @param env Runtime environment naming the directories to scan.
     * @return CommandEntry list for discovered external commands.
     */
    [[nodiscard]] std::vector<CommandEntry> resolve(const RuntimeEnvironment& env) override;

private:
    std::unique_ptr<ExternalMetadataProvider> _metadataProvider;
};

}  // namespace scrap::Command
