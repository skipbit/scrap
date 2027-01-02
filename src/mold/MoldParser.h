#pragma once

#include "mold/Mold.h"
#include "project/ManifestError.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Mold {

/**
 * @brief Where a mold states what is checked against the files around it. A
 *        key it does not state is where the file starts.
 */
struct MoldPositions {
    Project::SourcePosition name{};
    Project::SourcePosition version{};
    std::map<std::string, Project::SourcePosition> dependencies;  ///< By the name of the dependency.
};

/**
 * @brief What was read of a mold, with everything found wrong in it.
 */
struct ParsedMold {
    Mold mold;  ///< Whole only when there are no errors; what has one is left as it is by default.
    MoldPositions positions;
    /// The name of the directory the mold belongs in; unset when its version or revision could not be read.
    std::optional<std::string> versionDirectory;
    std::vector<Project::ManifestError> errors;
};

/**
 * @brief Read @p text as a mold.
 *
 * The keys are those of a dependency in scrap.toml, with what names and
 * describes the package. Nothing outside the text is looked at.
 *
 * @param file Path reported in errors.
 */
[[nodiscard]] ParsedMold parseMold(std::string_view text, const std::filesystem::path& file);

}  // namespace scrap::Mold
