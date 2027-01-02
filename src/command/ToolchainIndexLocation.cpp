#include "command/ToolchainIndexLocation.h"

#include "command/RuntimeEnvironment.h"
#include "install/IndexCopy.h"

#include <string>
#include <string_view>

namespace scrap::Command {

namespace {

constexpr std::string_view OfficialIndexUrl = "https://skipbit.github.io/scrap-toolchain/index.toml";

/// Where scrap 0.7.1 and earlier fetched it. The copies they saved are of use
/// until the index is fetched again.
constexpr std::string_view FormerOfficialIndexUrl = "https://raw.githubusercontent.com/skipbit/scrap-toolchain/main/index.toml";

}  // anonymous namespace

Install::IndexLocation toolchainIndexLocation(const RuntimeEnvironment& env)
{
    if (! env.toolchainIndexUrl.empty()) {
        return { .url = env.toolchainIndexUrl };
    }
    return { .url = std::string{ OfficialIndexUrl }, .formerUrl = std::string{ FormerOfficialIndexUrl } };
}

}  // namespace scrap::Command
