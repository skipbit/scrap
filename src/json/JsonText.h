#pragma once

#include "json/JsonValue.h"

#include <string>
#include <string_view>

namespace scrap::Json {

/**
 * @brief @p text as a JSON string, in quotes. A quote, a backslash and the
 *        control characters are escaped; every other byte is copied as it is.
 */
[[nodiscard]] std::string quoted(std::string_view text);

/**
 * @brief @p value as JSON text, indented by two spaces at each level, without
 *        a newline at the end.
 */
[[nodiscard]] std::string toText(const Value& value);

}  // namespace scrap::Json
