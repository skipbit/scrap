#pragma once

#include "cmake/ConfigureCommand.h"
#include "cmake/ToolchainFile.h"
#include "tool/ExternalTool.h"

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace scrap::Cmake {

/**
 * @brief The source of a CMake project.
 */
struct ProjectSource {
    std::filesystem::path root;  ///< Where its CMakeLists.txt is, absolute.
    /// For files that never change and must not be written to, the directory
    /// that holds them all, absolute: root or one above it. A copy of it is
    /// built, once.
    std::optional<std::filesystem::path> copied;
};

/**
 * @brief A CMake project to build and install.
 */
struct BuildRequest {
    Tool::ExternalTool cmake;
    Generator generator;  ///< As findGenerator() chose it.
    BuildTools tools;
    ProjectSource source;
    std::filesystem::path directory;     ///< Where everything of the build is kept, absolute.
    std::string buildType;               ///< Such as "Debug".
    std::vector<std::string> arguments;  ///< Those the project is configured with besides what scrap gives.
    unsigned parallelism = 1;
    bool offline = false;  ///< Keep what the project fetches with FetchContent from the network.
    /// Build without what the project says makes errors of warnings, where
    /// CMake can.
    bool ignoresWarningErrors = false;
};

/**
 * @brief What a build by CMake was doing when it failed.
 */
enum class BuildPhase : std::uint8_t {
    Configure,
    Build,
    Install,
};

/**
 * @brief CMake could not be run, or did not succeed.
 */
struct CmakeFailed {
    BuildPhase phase = BuildPhase::Configure;
    Tool::ToolFailure failure;
};

/**
 * @brief What a build by CMake needs on disk could not be put there.
 */
struct NotPrepared {
    std::filesystem::path path;
    std::string reason;
};

using BuildFailure = std::variant<CmakeFailed, NotPrepared>;

/**
 * @brief The generator of the build program on @p searchPaths: that of Ninja,
 *        else that of Make, or nothing without either.
 */
[[nodiscard]] std::optional<Generator> findGenerator(const std::vector<std::filesystem::path>& searchPaths);

/**
 * @brief Where CMake builds a project whose build is kept in @p directory.
 */
[[nodiscard]] std::filesystem::path binaryDirectory(const std::filesystem::path& directory);

/**
 * @brief Where a project whose build is kept in @p directory is installed.
 */
[[nodiscard]] std::filesystem::path installDirectory(const std::filesystem::path& directory);

/**
 * @brief Whether buildAndInstall() has nothing to do for @p request: a copy
 *        was installed from the same request. Files that can change are
 *        left for CMake to look at, as is a copy built offline once the
 *        request is not, which may lack what it could not fetch.
 */
[[nodiscard]] bool isInstalled(const BuildRequest& request);

/**
 * @brief Build the project of @p request and install it at
 *        installDirectory().
 *
 * A build left by the same request goes on from there, and one left by
 * another is removed first, but for what FetchContent fetched when the
 * request is offline and builds the same source. One build in a directory
 * waits for another to end. The compiler flags of the environment do not reach
 * CMake, nor do DESTDIR, which installs elsewhere, and the variables that
 * point git at a repository of the caller's. A copy is kept from
 * reading the git repository it lies in as its own. A request that ignores
 * warning errors is built without what the project says makes errors of
 * warnings, where CMake can. Compilers are asked for English, so their
 * warnings can be counted.
 *
 * @return What CMake wrote while it built, for a copy also in the builds this
 *         one went on from, or nothing when another build had installed the
 *         same meanwhile; else why it failed.
 */
[[nodiscard]] std::expected<std::optional<std::string>, BuildFailure> buildAndInstall(const BuildRequest& request);

}  // namespace scrap::Cmake
