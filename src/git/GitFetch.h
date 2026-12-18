#pragma once

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

namespace scrap::Git {

/**
 * @brief A repository to fetch from, and what fetching it may use.
 */
struct Remote {
    std::string repository;                          ///< Its URL, as git takes it.
    std::vector<std::filesystem::path> searchPaths;  ///< Where the git command is looked for, in order.
    std::filesystem::path workDirectory;             ///< A directory of the caller's to work in, which it removes.
};

/**
 * @brief What names a commit that may move.
 */
enum class RefKind : std::uint8_t {
    DefaultBranch,
    Tag,
    Branch,
};

/**
 * @brief The git command is in none of the search paths.
 */
struct GitNotFound { };

/**
 * @brief The git command could not be started, or its output not read.
 */
struct GitNotRun {
    std::filesystem::path program;
    std::error_code code;
};

/**
 * @brief The git command did not do what was asked of it.
 */
struct GitFailed {
    std::string repository;
    std::optional<int> exitCode;  ///< Set when it exited with a status other than 0.
    std::optional<int> signal;    ///< Set when a signal stopped it.
    std::string output;           ///< What it wrote.
};

/**
 * @brief The repository has no such tag or branch, or no default branch.
 */
struct RefNotFound {
    std::string repository;
    RefKind kind = RefKind::DefaultBranch;
    std::string name;
};

/**
 * @brief The repository has no such commit.
 */
struct CommitNotFound {
    std::string repository;
    std::string commit;
};

/**
 * @brief The repository has a submodule at @c path and does not say where to
 *        fetch it from, though it lists it in .gitmodules.
 */
struct SubmoduleWithoutUrl {
    std::string repository;
    std::string path;
};

/**
 * @brief Something in the work directory or the destination could not be made.
 */
struct WorkNotWritable {
    std::filesystem::path path;
    std::error_code code;
};

using GitError = std::variant<GitNotFound, GitNotRun, GitFailed, RefNotFound, CommitNotFound, SubmoduleWithoutUrl, WorkNotWritable>;

/**
 * @brief The full id of the commit that @p name, a tag or a branch, or the
 *        default branch stands for in @p remote now.
 *
 * The user's git settings give the credentials and the proxy, as for a git
 * command the user runs.
 *
 * @param name The tag or the branch; unused for the default branch.
 */
[[nodiscard]] std::expected<std::string, GitError> resolveRef(const Remote& remote, RefKind kind, const std::string& name);

/**
 * @brief Place the files of @p commit in @p destination, as the repository
 *        records them.
 *
 * Line endings stay as they are and no filter runs, whatever .gitattributes
 * and the user's settings say. No history and no .git is placed.
 *
 * Its submodules are placed with it, and theirs, as a recursive clone does
 * it: one .gitmodules does not list, or lists with "update = none", is left
 * an empty directory, and one on this machine is refused unless the user's
 * settings allow it. An error names the repository of the submodule it is
 * about.
 *
 * @param commit The full id of the commit.
 * @param destination An empty directory.
 */
[[nodiscard]] std::expected<void, GitError> placeCommit(const Remote& remote, const std::string& commit, const std::filesystem::path& destination);

}  // namespace scrap::Git
