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
 * @param fault What stops it being installed.
 * @param named The name in scrap.toml.
 * @param namedBarrier What stops every version @p named covers being
 *        installed, or nothing when one can be.
 */
[[nodiscard]] std::string renderFixedSelectionFault(std::string_view name, const Toolchain::IngotSelectionFault& fault, std::string_view named, const std::optional<Toolchain::IngotSelectionFault>& namedBarrier);

/**
 * @brief Report why installing @p specifier failed.
 */
[[nodiscard]] std::string renderInstallFailure(std::string_view specifier, const Install::IngotInstallFailure& failure);

}  // namespace scrap::Command
