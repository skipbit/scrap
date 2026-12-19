#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Cmake {

/// The environment variable that, set while CMake runs, has the toolchain file
/// keep FetchContent from the network.
inline constexpr std::string_view OfflineVariable = "SCRAP_CMAKE_OFFLINE";

/**
 * @brief What a CMake build compiles, archives and links with.
 */
struct BuildTools {
    std::filesystem::path cCompiler;                               ///< Absolute.
    std::filesystem::path cxxCompiler;                             ///< Absolute.
    std::filesystem::path archiver;                                ///< Absolute.
    std::vector<std::string> cArguments;                           ///< Given to every compile of a C source.
    std::vector<std::string> cxxArguments;                         ///< Given to every compile of a C++ source.
    std::vector<std::string> linkArguments;                        ///< Given to every link.
    std::vector<std::filesystem::path> runtimeLibraryDirectories;  ///< Where programs are linked with and find the compiler's runtime libraries, absolute.
};

/**
 * @brief The text of the CMake toolchain file that has a build use @p tools.
 *
 * The arguments are added as options of every directory rather than through
 * CMAKE_CXX_FLAGS and its like, so a build given flags of its own keeps
 * them: without -stdlib=libc++, a library compiles against another C++
 * library in silence.
 */
[[nodiscard]] std::string renderToolchainFile(const BuildTools& tools);

}  // namespace scrap::Cmake
