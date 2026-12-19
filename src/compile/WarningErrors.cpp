#include "compile/WarningErrors.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Compile {

namespace {

/// The flags that do nothing but make errors of warnings.
constexpr std::array<std::string_view, 3> ErrorFlags{ "-Werror", "-pedantic-errors", "--pedantic-errors" };

/// What the flag that makes an error of one warning starts with.
constexpr std::string_view NamedErrorPrefix = "-Werror=";

/// The one flag that names its warning in an older form.
constexpr std::string_view OlderNamedError = "-Werror-implicit-function-declaration";

/// The options that hand the next argument to a part of the compiler.
constexpr std::array<std::string_view, 2> ForwardingOptions{ "-Xclang", "-Xpreprocessor" };

}  // anonymous namespace

std::vector<std::string> withoutWarningErrors(const std::vector<std::string>& flags)
{
    std::vector<std::string> kept;
    kept.reserve(flags.size());
    for (const std::string& flag : flags) {
        if (flag.starts_with(NamedErrorPrefix)) {
            kept.push_back("-W" + flag.substr(NamedErrorPrefix.size()));
        } else if (flag == OlderNamedError) {
            kept.emplace_back("-Wimplicit-function-declaration");
        } else if (! std::ranges::contains(ErrorFlags, flag)) {
            kept.push_back(flag);
        } else if ((! kept.empty()) && std::ranges::contains(ForwardingOptions, kept.back())) {
            kept.pop_back();
        }
    }
    return kept;
}

}  // namespace scrap::Compile
