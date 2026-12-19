#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace scrap::Cmake {

/**
 * @brief What CMake writes a build for, and the program that runs it.
 */
struct Generator {
    std::string name;  ///< Such as "Ninja".
    std::filesystem::path program;

    friend bool operator==(const Generator&, const Generator&) = default;
};

/**
 * @brief How a CMake project is configured.
 */
struct Configuration {
    std::filesystem::path source;         ///< Where its CMakeLists.txt is, absolute.
    std::filesystem::path binary;         ///< Where CMake builds it, absolute.
    std::filesystem::path toolchainFile;  ///< Absolute.
    std::filesystem::path prefix;         ///< Where it is installed, absolute.
    Generator generator;
    std::string buildType;               ///< Such as "Debug".
    std::vector<std::string> arguments;  ///< Those the project is given besides, which win over the others.
};

/**
 * @brief The command that has the CMake at @p cmake configure a project to
 *        build static libraries.
 *
 * The prefix is given here rather than to the installation, as a project may
 * read it when it is configured. Libraries are installed in lib below it on
 * every system.
 */
[[nodiscard]] std::vector<std::string> configureCommand(const std::filesystem::path& cmake, const Configuration& configuration);

}  // namespace scrap::Cmake
