#pragma once

#include "command/RuntimeEnvironment.h"

namespace scrap::Command {

/**
 * @brief The RuntimeEnvironment of this process, read from its working
 *        directory, its executable and its environment variables.
 */
[[nodiscard]] RuntimeEnvironment currentRuntimeEnvironment();

}  // namespace scrap::Command
