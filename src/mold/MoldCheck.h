#pragma once

#include "project/ManifestError.h"

#include <cstddef>
#include <filesystem>
#include <vector>

namespace scrap::Mold {

/**
 * @brief What checking molds found.
 */
struct MoldCheckResult {
    std::size_t checked = 0;                     ///< How many molds were looked at.
    std::vector<Project::ManifestError> errors;  ///< Mold by mold, each in the order of its lines.
};

/**
 * @brief Check the mold in @p file: that it is a mold, that its name and
 *        version are those of the directories it is in, and that the channel
 *        those are in has its dependencies.
 *
 * @param file The path of a mold.toml, absolute.
 */
[[nodiscard]] MoldCheckResult checkMold(const std::filesystem::path& file);

/**
 * @brief Check every mold of the channel in @p directory as checkMold()
 *        checks one. A channel without a mold is an error, as nothing would
 *        have been checked.
 *
 * @param directory Where the directories of the packages are, absolute.
 */
[[nodiscard]] MoldCheckResult checkChannel(const std::filesystem::path& directory);

}  // namespace scrap::Mold
