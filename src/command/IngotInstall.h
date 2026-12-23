#pragma once

#include "install/IngotInstaller.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/IngotSelection.h"

#include <filesystem>
#include <optional>
#include <string>

namespace scrap::Command {

/**
 * @brief Install @p selected, reporting each step, the failure or the result
 *        on standard error.
 *
 * @param scrapHome Where the toolchain is installed.
 * @param selected The ingot to install.
 * @param environment The host the toolchain is installed on.
 * @param bundle The file of root certificates to verify the download host with.
 * @param inPlace What becomes of a toolchain found in place.
 * @param failedText The text the failure message names the toolchain by.
 * @param shownName The name the Installed line shows.
 * @return Whether the installation succeeded.
 */
[[nodiscard]] bool installIngotReporting(const std::filesystem::path& scrapHome,
                                         const Toolchain::SelectedIngot& selected,
                                         const Toolchain::HostEnvironment& environment,
                                         const std::optional<std::filesystem::path>& bundle,
                                         Install::ToolchainInPlace inPlace,
                                         const std::string& failedText,
                                         const std::string& shownName);

}  // namespace scrap::Command
