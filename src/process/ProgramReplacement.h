#pragma once

#include <string>
#include <system_error>
#include <vector>

namespace scrap::Process {

/**
 * @brief Run a program in place of this one.
 *
 * The program takes over this process, with its terminal, its environment and
 * its working directory, so whoever started this process sees how the program
 * ends. It is started directly, without a shell, so each argument reaches it
 * as written. What the C streams hold is written out first.
 *
 * @param arguments The command line; the first is the path of the program.
 * @return Why the program could not be started: invalid_argument for an empty
 *   command line. It returns only then.
 */
[[nodiscard]] std::error_code replaceProgram(const std::vector<std::string>& arguments);

}  // namespace scrap::Process
