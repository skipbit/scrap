#pragma once

#include "command/OptionSchema.h"

#include <string>
#include <string_view>

namespace scrap::Command {

/**
 * @brief The flag @p name, which takes no value, described as @p description.
 */
[[nodiscard]] OptionDef flagOption(std::string_view name, std::string description);

}  // namespace scrap::Command
