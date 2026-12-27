#pragma once

#include "fetch/UrlFetch.h"
#include "install/IngotInstaller.h"
#include "toolchain/IngotSelection.h"

#include <string>
#include <string_view>

namespace scrap::Command {

/**
 * @brief Report why the index offers nothing to install for @p specifier.
 */
[[nodiscard]] std::string renderSelectionFault(std::string_view specifier, const Toolchain::IngotSelectionFault& fault);

/**
 * @brief Report why the index does not offer the toolchain scrap.lock fixes.
 *
 * @param name The toolchain, as <family>@<version>.
 * @param named The [toolchain] name of the project, which covers @p name.
 * @param fault What stops it being installed.
 */
[[nodiscard]] std::string renderFixedSelectionFault(std::string_view name, std::string_view named, const Toolchain::IngotSelectionFault& fault);

/**
 * @brief Report why installing @p specifier failed.
 */
[[nodiscard]] std::string renderInstallFailure(std::string_view specifier, const Install::IngotInstallFailure& failure);

}  // namespace scrap::Command
