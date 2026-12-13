#pragma once

#include "tar/TarExtractor.h"

#include <string>
#include <system_error>

namespace scrap::Tar {

/**
 * @brief @p error in words, to follow "cannot ...:" in a report.
 */
[[nodiscard]] std::string describeExtractError(const ExtractError& error);

/**
 * @brief What the operating system reported for @p error, or nothing when the
 *        archive itself is at fault.
 */
[[nodiscard]] std::error_code systemFailureOf(const ExtractError& error);

}  // namespace scrap::Tar
