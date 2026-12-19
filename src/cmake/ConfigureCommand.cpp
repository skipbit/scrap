#include "cmake/ConfigureCommand.h"

#include <charconv>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Cmake {

namespace {

/// The first CMake with --compile-no-warning-as-error, its major and minor.
constexpr std::pair FirstIgnoringWarningErrors{ 3, 24 };

}  // anonymous namespace

bool canIgnoreWarningErrors(const std::string_view version)
{
    std::pair<int, int> found;
    const char* const end = version.data() + version.size();
    const auto major = std::from_chars(version.data(), end, found.first);
    if ((major.ec != std::errc{}) || (major.ptr == end) || (*major.ptr != '.')) {
        return false;
    }
    const auto minor = std::from_chars(major.ptr + 1, end, found.second);
    return (minor.ec == std::errc{}) && (found >= FirstIgnoringWarningErrors);
}

std::vector<std::string> configureCommand(const std::filesystem::path& cmake, const Configuration& configuration)
{
    std::vector<std::string> command{
        cmake.string(),
        "-S",
        configuration.source.string(),
        "-B",
        configuration.binary.string(),
        "-G",
        configuration.generator.name,
        "-DCMAKE_MAKE_PROGRAM=" + configuration.generator.program.string(),
        "-DCMAKE_TOOLCHAIN_FILE=" + configuration.toolchainFile.string(),
        "-DCMAKE_BUILD_TYPE=" + configuration.buildType,
        "-DCMAKE_INSTALL_PREFIX=" + configuration.prefix.string(),
        // Without a type, a project that declares it as a path has CMake make it absolute.
        "-DCMAKE_INSTALL_LIBDIR:PATH=lib",
        "-DBUILD_SHARED_LIBS=OFF",
    };
    if (configuration.ignoresWarningErrors) {
        command.emplace_back("--compile-no-warning-as-error");
    }
    command.insert(command.end(), configuration.arguments.begin(), configuration.arguments.end());
    return command;
}

}  // namespace scrap::Cmake
