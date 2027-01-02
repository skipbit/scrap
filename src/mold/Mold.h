#pragma once

#include "project/Manifest.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace scrap::Mold {

/// The file that holds a mold, in the directory of its version.
inline constexpr const char* MoldFileName = "mold.toml";

/**
 * @brief What a mold makes.
 */
enum class MoldKind : std::uint8_t {
    Library,
    Tool
};

/**
 * @brief The environments a mold states it builds in, and those it does not,
 *        each an operating system and a processor, such as linux-x86_64.
 */
struct Platforms {
    std::vector<std::string> supported;
    std::vector<std::string> unsupported;
};

/**
 * @brief A dependency of a mold, which is a package of the same channel.
 */
struct MoldDependency {
    std::string name;
    std::string version;                  ///< The lowest version that will do.
    bool forwardsPublicSettings = false;  ///< Whether its public settings also reach what uses the package.
};

/**
 * @brief How to make one version of one package, as its mold.toml states it.
 */
struct Mold {
    std::string name;
    std::string version;
    std::uint64_t revision = 0;  ///< How many times the mold of this version has been revised.
    MoldKind kind = MoldKind::Library;
    std::string license;
    std::string description;
    std::string homepage;
    std::string url;     ///< The archive of the source.
    std::string sha256;  ///< Of the archive, in lower-case hexadecimal.
    /// The series of versions this one can stand in for; unset when its version tells.
    std::optional<std::string> compatibility;
    std::vector<std::filesystem::path> headers;  ///< What a user of the library includes.
    Project::DependencyBuild build;
    Platforms platforms;
    std::vector<MoldDependency> dependencies;  ///< In the order of their names.
};

/**
 * @brief The name of the directory @p mold is kept in, below
 *        that of its package: the version, with the revision after a plus sign
 *        from the first revision on, such as 11.1.4+1.
 */
[[nodiscard]] std::string versionDirectoryName(const Mold& mold);

}  // namespace scrap::Mold
