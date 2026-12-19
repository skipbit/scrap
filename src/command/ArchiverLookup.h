#pragma once

#include <expected>
#include <filesystem>
#include <vector>

namespace scrap::Command {

/**
 * @brief The archiver that goes with @p compiler, as
 *        Toolchain::findArchiver() finds it, reporting on standard error why
 *        there is none.
 *
 * @return The archiver, or the exit code of the failure it reported (1).
 */
[[nodiscard]] std::expected<std::filesystem::path, int> lookUpArchiver(const std::filesystem::path& compiler, const std::vector<std::filesystem::path>& searchPaths);

}  // namespace scrap::Command
