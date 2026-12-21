#pragma once

#include "command/RuntimeEnvironment.h"
#include "toolchain/IngotSelection.h"
#include "toolchain/ToolchainIndex.h"

#include <expected>
#include <filesystem>
#include <optional>
#include <string>

namespace scrap::Command {

/**
 * @brief The toolchain index to install from: fetched again or, when that
 *        fails, the copy saved before, which is then warned of on standard
 *        error.
 *
 * @param env The environment of the command, which names the index.
 * @param scrapHome Where the copy of the index is kept.
 * @param host The host the toolchain is installed on.
 * @param bundle The file of root certificates to verify the index host with.
 * @return The index, or the error lines of why there is none.
 */
[[nodiscard]] std::expected<Toolchain::ToolchainIndex, std::string> indexToInstallFrom(const RuntimeEnvironment& env,
                                                                                       const std::filesystem::path& scrapHome,
                                                                                       const Toolchain::InstallingHost& host,
                                                                                       const std::optional<std::filesystem::path>& bundle);

}  // namespace scrap::Command
