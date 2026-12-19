#include "cmake/ConfigureCommand.h"

#include <filesystem>
#include <string>
#include <vector>

namespace scrap::Cmake {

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
    command.insert(command.end(), configuration.arguments.begin(), configuration.arguments.end());
    return command;
}

}  // namespace scrap::Cmake
