#pragma once

#include "project/Manifest.h"
#include "project/ManifestError.h"

#include <toml++/toml.hpp>

#include <expected>
#include <filesystem>
#include <vector>

namespace scrap::Project {

/**
 * @brief Read the [dependencies] table of a manifest.
 *
 * Each entry is a table that names one source: git, with at most one of tag,
 * branch and rev; url, with sha256 if any; or path. A key the entry does not
 * take is reported with the keys it takes, and one a later version reads,
 * version or features, with the advice to update scrap. A bare string, such
 * as fmt = "10.2.1", is kept for the name and version of the official
 * registry and is reported with how to write the dependency instead.
 *
 * @param file Path reported in errors.
 * @param root The whole manifest.
 * @return The dependencies in the order of their names, none when the table
 *         is not there, or the first error found.
 */
[[nodiscard]] std::expected<std::vector<Dependency>, ManifestError> parseDependencies(const std::filesystem::path& file, const toml::table& root);

}  // namespace scrap::Project
