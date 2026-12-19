#include "compile/WarningCount.h"

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <string_view>

namespace scrap::Compile {

namespace {

/// What a warning of the compiler itself starts with.
constexpr std::string_view WarningStart = "warning: ";

/// What stands between where a warning is and what it says.
constexpr std::string_view WarningMark = ": warning: ";

/**
 * Whether @p line starts a warning. The lines of source a diagnostic quotes
 * are indented.
 */
bool startsWarning(const std::string_view line)
{
    return line.starts_with(WarningStart) || ((! line.starts_with(' ')) && line.contains(WarningMark));
}

}  // anonymous namespace

std::size_t countWarnings(const std::string_view output)
{
    return static_cast<std::size_t>(std::ranges::count_if(output | std::views::split('\n'), [](const auto& line) {
        return startsWarning(std::string_view{ line });
    }));
}

}  // namespace scrap::Compile
