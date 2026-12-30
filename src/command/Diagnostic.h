#pragma once

#include <string>
#include <vector>

namespace scrap::Command {

/**
 * @brief What a command tells of a failure: what went wrong, what more is
 *        known of it, and what to do next.
 *
 * @c message is reported as an error or as a warning alike.
 *
 * Each text is one line, without the word it is introduced by and without
 * its newline.
 */
struct Diagnostic {
    std::string message;
    std::vector<std::string> notes;
    std::vector<std::string> hints;
};

/**
 * @brief The lines that report @p diagnostic as an error.
 */
[[nodiscard]] std::string renderAsError(const Diagnostic& diagnostic);

/**
 * @brief The lines that report @p diagnostic as a warning, for what a command
 *        goes on without.
 */
[[nodiscard]] std::string renderAsWarning(const Diagnostic& diagnostic);

}  // namespace scrap::Command
