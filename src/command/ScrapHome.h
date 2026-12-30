#pragma once

#include "command/Diagnostic.h"
#include "command/RuntimeEnvironment.h"

#include <expected>
#include <filesystem>

namespace scrap::Command {

/**
 * @brief The directory scrap keeps toolchains and the global default in.
 *
 * @return SCRAP_HOME, or what to report when there is none.
 */
[[nodiscard]] std::expected<std::filesystem::path, Diagnostic> requireScrapHome(const RuntimeEnvironment& env);

}  // namespace scrap::Command
