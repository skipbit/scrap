#pragma once

#include "project/DependencyGraph.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

namespace scrap::Project {

/// The name of the lockfile in the project root.
inline constexpr std::string_view LockfileName = "scrap.lock";

/// The format of the lockfile this version reads and writes.
inline constexpr std::int64_t LockfileVersion = 1;

/**
 * @brief A git dependency fixed at the commit its source resolved to.
 */
struct LockedGit {
    GitSource source;    ///< As the manifest declares it, to tell when that changes.
    std::string commit;  ///< In lowercase hexadecimal.

    friend bool operator==(const LockedGit&, const LockedGit&) = default;
};

/**
 * @brief A URL dependency fixed by the hash of its archive.
 */
struct LockedUrl {
    std::string url;
    std::string hash;  ///< sha256:<64 hexadecimal digits>.

    friend bool operator==(const LockedUrl&, const LockedUrl&) = default;
};

/**
 * @brief A dependency in a directory of this machine, which is never fixed.
 */
struct LockedPath {
    std::filesystem::path path;  ///< Where it is: relative to the project root, or absolute.

    friend bool operator==(const LockedPath&, const LockedPath&) = default;
};

/**
 * @brief One dependency as the lockfile fixes it.
 */
struct LockedDependency {
    std::string name;
    std::variant<LockedGit, LockedUrl, LockedPath> source;

    friend bool operator==(const LockedDependency&, const LockedDependency&) = default;
};

/**
 * @brief The toolchain a project is built with, as the lockfile fixes it.
 */
struct LockedToolchain {
    std::string name;  ///< <family>@<version>, or system, whose version is not fixed.
    /// The digest of its archive for each OS and architecture, such as
    /// linux-x86_64, as sha256:<64 hexadecimal digits>; none for system.
    std::map<std::string, std::string> digests;

    friend bool operator==(const LockedToolchain&, const LockedToolchain&) = default;
};

/**
 * @brief What scrap.lock holds.
 */
struct Lockfile {
    std::optional<LockedToolchain> toolchain = std::nullopt;  ///< Nothing when the manifest names none.
    std::vector<LockedDependency> dependencies;               ///< In the order of their names.

    friend bool operator==(const Lockfile&, const Lockfile&) = default;
};

/**
 * @brief What scrap.lock holds for @p graph and @p toolchain: the URL and the
 *        hash of each archive, what names each commit and its id, and the path
 *        of any other dependency that no fetched one holds, in the order of
 *        their names.
 */
[[nodiscard]] Lockfile lockfileOf(const DependencyGraph& graph, std::optional<LockedToolchain> toolchain);

/**
 * @brief The SHA-256, in hexadecimal digits, that @p lockfile fixes for the
 *        archive of the dependency @p name from @p url, or nothing when it
 *        fixes none for that name and URL.
 */
[[nodiscard]] std::optional<std::string> lockedSha256Of(const Lockfile& lockfile, std::string_view name, std::string_view url);

/**
 * @brief The commit that @p lockfile fixes for the dependency @p name from
 *        @p source, or nothing when it fixes none for that name, repository
 *        and tag, branch or commit.
 */
[[nodiscard]] std::optional<std::string> lockedCommitOf(const Lockfile& lockfile, std::string_view name, const GitSource& source);

/**
 * @brief @p lockfile without its git dependencies, so that resolving with it
 *        asks their repositories for the commits they name now.
 */
[[nodiscard]] Lockfile withoutCommits(Lockfile lockfile);

/**
 * @brief @p lockfile without those of its git dependencies that @p names
 *        names, as withoutCommits() leaves out all.
 */
[[nodiscard]] Lockfile withoutCommitsOf(Lockfile lockfile, const std::vector<std::string>& names);

/**
 * @brief Read lockfile text.
 *
 * A version this scrap does not read is reported with the advice to update
 * scrap, before anything else of the file is read.
 *
 * @param text TOML text of the lockfile.
 * @param file Path reported in errors. Not read from.
 * @return What the lockfile holds, or the first error found.
 */
[[nodiscard]] std::expected<Lockfile, ManifestError> parseLockfile(std::string_view text, const std::filesystem::path& file);

/**
 * @brief @p lockfile as the text of scrap.lock: the version, the toolchain,
 *        then each dependency in the order of their names.
 */
[[nodiscard]] std::string renderLockfile(const Lockfile& lockfile);

/**
 * @brief Read the lockfile of the project at @p projectRoot.
 *
 * @return What it holds, nothing when the project has no lockfile, or why
 *         it could not be read.
 */
[[nodiscard]] std::expected<std::optional<Lockfile>, ManifestError> loadLockfile(const std::filesystem::path& projectRoot);

/**
 * @brief Write @p lockfile as the lockfile of the project at @p projectRoot.
 *
 * A lockfile that fixes nothing is not written, and one already there is
 * removed, so a project that names no toolchain and has no dependencies has
 * none. A file that already
 * holds the same text is left as it is.
 *
 * @return Why the lockfile could not be written or removed; nothing when it
 *         was.
 */
[[nodiscard]] std::error_code storeLockfile(const std::filesystem::path& projectRoot, const Lockfile& lockfile);

}  // namespace scrap::Project
