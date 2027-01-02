#pragma once

#include "command/RuntimeEnvironment.h"
#include "install/IndexCopy.h"

namespace scrap::Command {

/**
 * @brief Where the toolchain index is: at SCRAP_TOOLCHAIN_INDEX when it is
 *        set, at the official channel's otherwise.
 */
[[nodiscard]] Install::IndexLocation toolchainIndexLocation(const RuntimeEnvironment& env);

}  // namespace scrap::Command
