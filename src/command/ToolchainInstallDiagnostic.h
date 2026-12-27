#pragma once

#include "fetch/UrlFetch.h"
#include "install/IngotInstaller.h"
#include "toolchain/IngotSelection.h"

#include <optional>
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
 * @param offered The name in scrap.toml, when the index offers a version it
 *        covers.
 * @param fault What stops it being installed.
 */
[[nodiscard]] std::string renderFixedSelectionFault(std::string_view name, const std::optional<std::string>& offered, const Toolchain::IngotSelectionFault& fault);

/**
 * @brief Report why installing @p specifier failed.
 */
[[nodiscard]] std::string renderInstallFailure(std::string_view specifier, const Install::IngotInstallFailure& failure);

}  // namespace scrap::Command
