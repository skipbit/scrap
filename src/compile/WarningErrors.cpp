#include "compile/WarningErrors.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Compile {

namespace {

/// The flags that do nothing but make errors of warnings.
constexpr std::array<std::string_view, 3> ErrorFlags{ "-Werror", "-pedantic-errors", "--pedantic-errors" };

/// What the flag that makes an error of one warning starts with.
constexpr std::string_view NamedErrorPrefix = "-Werror=";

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

std::vector<std::string> withoutWarningErrors(const std::vector<std::string>& flags)
{
    std::vector<std::string> kept;
    kept.reserve(flags.size());
    for (const std::string& flag : flags) {
        if (flag.starts_with(NamedErrorPrefix)) {
            kept.push_back("-W" + flag.substr(NamedErrorPrefix.size()));
        } else if (! std::ranges::contains(ErrorFlags, flag)) {
            kept.push_back(flag);
        }
    }
    return kept;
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
