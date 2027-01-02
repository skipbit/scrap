#pragma once

#include "project/Manifest.h"
#include "project/ManifestError.h"

#include <toml++/toml.hpp>

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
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

/**
 * @brief Read the git source that @p table names: its repository, and at most
 *        one of tag, branch and rev, or the head of the default branch.
 *
 * rev takes the full id of a commit, which is returned in lower case.
 *
 * @param prefix Dotted prefix for reported keys.
 */
[[nodiscard]] std::expected<GitSource, ManifestError> parseGitSource(const std::filesystem::path& file, const toml::table& table, std::string_view prefix);

/**
 * @brief Read whether the dependency in @p table passes its public settings
 *        on, from its public key; false when it has none.
 *
 * @param prefix Dotted prefix for reported keys.
 */
[[nodiscard]] std::expected<bool, ManifestError> parsePublic(const std::filesystem::path& file, const toml::table& table, std::string_view prefix);

/**
 * @brief Read @p node, the sha256 key of an archive, in lower case.
 *
 * @param prefix Dotted prefix for reported keys.
 */
[[nodiscard]] std::expected<std::string, ManifestError> parseSha256(const std::filesystem::path& file, const toml::node& node, std::string_view prefix);

/**
 * @brief The key that names a point of kind @p point, or nothing for the
 *        default branch.
 */
[[nodiscard]] std::optional<std::string_view> gitPointKeyOf(GitPointKind point);

}  // namespace scrap::Project
