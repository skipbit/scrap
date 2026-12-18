#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace scrap::Git {

/**
 * @brief A place in a commit where a commit of another repository belongs.
 */
struct Submodule {
    std::string path;    ///< Where it belongs, from the top of the commit.
    std::string commit;  ///< The full id of the commit that belongs there.
};

/**
 * @brief What .gitmodules says of the submodule at a path.
 */
struct SubmoduleSettings {
    std::string path;
    std::string url;     ///< As written; empty when there is none.
    std::string update;  ///< As written; "none" when it is not to be fetched unasked.
};

/**
 * @brief The submodules in @p tree, what "git ls-tree -r -z" writes.
 */
[[nodiscard]] std::vector<Submodule> submodulesIn(std::string_view tree);

/**
 * @brief The settings of each submodule in @p entries, what "git config -z
 *        --list" writes of .gitmodules.
 *
 * As git takes it, the last of several values of a setting counts.
 */
[[nodiscard]] std::vector<SubmoduleSettings> submoduleSettingsIn(std::string_view entries);

/**
 * @brief The URL of a submodule: @p url as it is, or resolved as git does it
 *        against @p parent, the URL of the repository that has the
 *        submodule, when it starts with "./" or "../".
 */
[[nodiscard]] std::string submoduleUrl(const std::string& parent, const std::string& url);

/**
 * @brief Why the files of a submodule cannot be placed at @p path under
 *        @p root, or no error.
 *
 * A file system that takes two names for one may have a symbolic link on the
 * way, which would lead out of @p root.
 */
[[nodiscard]] std::error_code checkSubmodulePlace(const std::filesystem::path& root, const std::filesystem::path& path);

}  // namespace scrap::Git
