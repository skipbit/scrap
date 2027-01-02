#pragma once

#include "mold/MoldCheck.h"

#include <string>

namespace scrap::Command {

/**
 * @brief What @p result says to a reader: a line for each error, and how many
 *        molds were checked.
 *
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderMoldCheck(const Mold::MoldCheckResult& result);

/**
 * @brief What @p result says to a program, as one JSON object: version, the
 *        version of this form; checked, how many molds were checked; and
 *        errors, each with file, line, column, key and message. line, column
 *        and key are null where an error is about the whole file.
 *
 * @return Text for standard output, ending in a newline.
 */
[[nodiscard]] std::string renderMoldCheckAsJson(const Mold::MoldCheckResult& result);

}  // namespace scrap::Command
