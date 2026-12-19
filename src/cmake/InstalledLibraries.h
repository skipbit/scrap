#pragma once

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <vector>

namespace scrap::Cmake {

/**
 * @brief No static library a build installed goes by a name.
 */
struct LibraryNotInstalled {
    std::string name;
    std::vector<std::string> installed;  ///< The names the static libraries it installed go by, sorted.
};

/**
 * @brief The static libraries that go by @p names among those the build kept
 *        in @p directory installed.
 *
 * A name is that of a file, x for libx.a, or else that of the target that
 * builds the file, as a project may name the file of a debug build otherwise:
 * fmt is libfmtd.a then.
 *
 * @param directory The directory of a build that buildAndInstall() finished.
 * @return The files, absolute, in the order of @p names, or the first name
 *         without one.
 */
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, LibraryNotInstalled> findLibraries(const std::filesystem::path& directory,
                                                                                                   const std::vector<std::string>& names);

}  // namespace scrap::Cmake
