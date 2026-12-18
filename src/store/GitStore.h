#pragma once

#include "git/GitFetch.h"
#include "store/SourceEntries.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace scrap::Store {

/**
 * @brief A git repository, and what fetching from it may use.
 */
struct GitStoreSource {
    std::filesystem::path scrapHome;
    std::string repository;                          ///< Its URL, as git takes it.
    std::vector<std::filesystem::path> searchPaths;  ///< Where the git command is looked for, in order.
};

using GitStoreError = std::variant<Git::GitError, StoreNotWritable>;

/**
 * @brief The full id of the commit that a tag, a branch or the default
 *        branch of @p source stands for now.
 *
 * @param name The tag or the branch; unused for the default branch.
 */
[[nodiscard]] std::expected<std::string, GitStoreError> resolveGitRef(const GitStoreSource& source, Git::RefKind kind, const std::string& name);

/**
 * @brief The directory that holds the files of @p commit in the store below
 *        @p scrapHome, or nothing when the store does not hold them.
 */
[[nodiscard]] std::optional<std::filesystem::path> heldGitCommit(const std::filesystem::path& scrapHome, const std::string& commit);

/**
 * @brief The directory in the store that holds the files of @p commit and of
 *        its submodules, fetched from @p source only when the store does not
 *        hold them yet.
 *
 * The store keeps each commit by its id and shares it among projects. What
 * it returns is never written to again. Processes that obtain the same
 * commit at once take turns, and one finds what the other placed.
 *
 * @param commit The full id of the commit, in lowercase.
 */
[[nodiscard]] std::expected<std::filesystem::path, GitStoreError> obtainGitCommit(const GitStoreSource& source, const std::string& commit);

}  // namespace scrap::Store
