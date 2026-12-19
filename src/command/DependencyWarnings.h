#pragma once

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <map>
#include <string>
#include <string_view>

namespace scrap::Command {

/**
 * @brief What compilers warned of while one dependency was built.
 */
struct BuildWarnings {
    std::size_t count = 0;
    std::string text;  ///< All they wrote with the warnings, as printableOutput() prints it without colour.
};

/**
 * @brief The warnings of each fetched dependency a build compiled sources of,
 *        by its name.
 */
using DependencyWarnings = std::map<std::string, BuildWarnings>;

/**
 * @brief Add @p output to @p warnings when a compiler warned in it.
 *
 * @return Whether it was added; what holds no warning is for the caller to
 *         write.
 */
[[nodiscard]] bool takeWarnings(BuildWarnings& warnings, std::string_view output);

/**
 * @brief Write the warnings of the dependency @p name to warnings.txt, and to
 *        @p out how many there are and where they can be read.
 *
 * Without any warning, a file an earlier build left is removed and nothing is
 * written. When the file cannot be written, the warnings go to @p out.
 *
 * @param out Where the messages go.
 * @param directory Where what the dependency builds is written, absolute.
 * @param name The name of the dependency.
 * @param warnings What compilers warned of in this build.
 */
void reportWarnings(std::ostream& out, const std::filesystem::path& directory, const std::string& name, const BuildWarnings& warnings);

}  // namespace scrap::Command
