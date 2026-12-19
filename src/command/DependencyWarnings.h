#pragma once

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>
#include <system_error>

namespace scrap::Command {

/**
 * @brief What compilers warned of while one dependency was built.
 */
struct BuildWarnings {
    std::size_t count = 0;
    std::string text;  ///< All they wrote with the warnings, as printableOutput() prints it without colour.
};

/**
 * @brief Add @p output to @p warnings when a compiler warned in it.
 */
void takeWarnings(BuildWarnings& warnings, std::string_view output);

/**
 * @brief Whether a compiler warned in @p output, which may have colour.
 */
[[nodiscard]] bool holdsWarnings(std::string_view output);

/**
 * @brief Keep @p warnings in @p file, or remove the file when there are none.
 *
 * A file that cannot be removed is left, and no error is returned.
 *
 * @return Why the file could not be written, if so.
 */
[[nodiscard]] std::error_code keepWarnings(const std::filesystem::path& file, const BuildWarnings& warnings);

/**
 * @brief The message that says how many warnings the dependency @p name has
 *        and where they can be read, or nothing without a warning.
 *
 * When @p written is an error, the warnings come first, and the message says
 * why @p file could not be written.
 *
 * @param name The name of the dependency.
 * @param warnings What compilers warned of in this build.
 * @param file Where the warnings are kept.
 * @param written What keepWarnings() returned.
 */
[[nodiscard]] std::string renderDependencyWarnings(std::string_view name, const BuildWarnings& warnings, const std::filesystem::path& file, std::error_code written);

/**
 * @brief Whether @p warnings are those warnings.txt in @p directory holds, so
 *        reportWarnings() told of them.
 */
[[nodiscard]] bool areReported(const std::filesystem::path& directory, const BuildWarnings& warnings);

/**
 * @brief Keep the warnings of the dependency @p name in warnings.txt, and
 *        write to @p out how many there are and where they can be read.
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
