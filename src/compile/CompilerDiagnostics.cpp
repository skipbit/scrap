#include "compile/CompilerDiagnostics.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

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

/// What gcc and clang put before the name of a warning that is an error, at
/// the end of the line that says so.
constexpr std::array<std::string_view, 2> ErrorNamePrefixes{ "[-Werror=", "[-Werror,-W" };

/**
 * The name of the warning the diagnostic @p line makes an error of, or an
 * empty one.
 */
std::string_view warningMadeErrorIn(const std::string_view line)
{
    if (! line.ends_with(']')) {
        return {};
    }
    for (const std::string_view prefix : ErrorNamePrefixes) {
        if (const std::size_t start = line.rfind(prefix); start != std::string_view::npos) {
            const std::size_t name = start + prefix.size();
            return line.substr(name, line.size() - name - 1);
        }
    }
    return {};
}

}  // anonymous namespace

std::size_t countWarnings(const std::string_view output)
{
    return static_cast<std::size_t>(std::ranges::count_if(output | std::views::split('\n'), [](const auto& line) {
        return startsWarning(std::string_view{ line });
    }));
}

std::vector<std::string> warningsMadeErrors(const std::string_view output)
{
    std::vector<std::string> names;
    for (const auto& line : output | std::views::split('\n')) {
        const std::string_view name = warningMadeErrorIn(std::string_view{ line });
        if ((! name.empty()) && (! std::ranges::contains(names, name))) {
            names.emplace_back(name);
        }
    }
    return names;
}

}  // namespace scrap::Compile
