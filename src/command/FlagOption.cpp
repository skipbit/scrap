#include "command/FlagOption.h"

#include "command/OptionSchema.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace scrap::Command {

OptionDef flagOption(const std::string_view name, std::string description)
{
    return OptionDef{
        .longName = std::string{ name },
        .shortName = std::nullopt,
        .type = OptionValueType::Bool,
        .required = false,
        .description = std::move(description),
        .valueName = {},
        .defaultValue = std::nullopt,
        .choices = {}
    };
}

}  // namespace scrap::Command
