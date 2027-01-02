#pragma once

#include <filesystem>
#include <optional>

namespace scrap::Process {

/**
 * @brief The file this process runs, with symbolic links resolved.
 *
 * @return Its absolute path, or nothing when the system does not tell it.
 */
[[nodiscard]] std::optional<std::filesystem::path> currentExecutable();

}  // namespace scrap::Process
