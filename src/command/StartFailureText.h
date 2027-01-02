#pragma once

#include <filesystem>
#include <string>
#include <system_error>

namespace scrap::Command {

/**
 * @brief Describe an executable that could not be started, and what to do next.
 *
 * @param executable The executable, absolute.
 * @param code What the operating system reported.
 * @return Text for standard error, each line ending in a newline.
 */
[[nodiscard]] std::string renderExecutableNotStarted(const std::filesystem::path& executable, const std::error_code& code);

}  // namespace scrap::Command
