#pragma once

#include "project/Manifest.h"
#include "project/ManifestError.h"

#include <toml++/toml.hpp>

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Project {

/**
 * @brief A string read out of the manifest, kept with the node it came from
 *        so a later check can point at where the user wrote it.
 */
struct StringField {
    std::string value;
    const toml::node* node = nullptr;
};

/**
 * @brief Convert a toml++ source position to the one reported to the user.
 */
[[nodiscard]] SourcePosition toPosition(const toml::source_position& from);

/**
 * @brief Join a table name and a key into the dotted form used in
 *        diagnostics; the key alone at the top level, where the name is empty.
 */
[[nodiscard]] std::string dotted(std::string_view table, std::string_view key);

/**
 * @brief An error pointing at where @p node starts.
 */
[[nodiscard]] ManifestError errorAt(const std::filesystem::path& file, const toml::node& node, std::string key, std::string message);

/**
 * @brief An error that cannot be tied to a position in the file.
 */
[[nodiscard]] ManifestError errorWithoutPosition(const std::filesystem::path& file, std::string key, std::string message);

/**
 * @brief Read @p node as a non-empty string.
 */
[[nodiscard]] std::expected<StringField, ManifestError> readString(const std::filesystem::path& file, const toml::node& node, std::string key);

/**
 * @brief Read a string key of @p table that must be present.
 */
[[nodiscard]] std::expected<StringField, ManifestError> requireString(const std::filesystem::path& file,
                                                                      const toml::table& table,
                                                                      std::string_view tableName,
                                                                      std::string_view key);

/**
 * @brief Reject a name that cannot stand as an artifact name on disk.
 *
 * A name reaches the filesystem as the last component of an output path, so
 * one carrying a separator or a parent-directory reference would place the
 * artifact outside the directory the caller chose.
 */
[[nodiscard]] std::expected<void, ManifestError> validateName(const std::filesystem::path& file, const StringField& field, std::string key);

/**
 * @brief Reject a path that does not stay inside the directory it is
 *        relative to, which @p root names as the message reads it.
 */
[[nodiscard]] std::expected<void, ManifestError> validatePathInside(const std::filesystem::path& file,
                                                                    const StringField& field,
                                                                    std::string key,
                                                                    std::string_view root);

/**
 * @brief Reject a key this version does not recognise.
 *
 * Ignoring it would turn a typo into silence: a manifest that says [[bins]],
 * or that writes bin = [] below the [package] header so the key lands inside
 * that table, would load as though the declaration had never been written and
 * be built from the default layout without a word.
 *
 * @param file Path reported in errors.
 * @param table Table to check.
 * @param prefix Dotted prefix for reported keys; empty at the top level.
 * @param known Keys this version reads or reserves.
 */
[[nodiscard]] std::expected<void, ManifestError> rejectUnknownKeys(const std::filesystem::path& file,
                                                                   const toml::table& table,
                                                                   std::string_view prefix,
                                                                   std::span<const std::string_view> known);

/**
 * @brief Add to @p errors each key of @p table that @p known does not hold,
 *        as rejectUnknownKeys() reports one.
 *
 * @param reported Keys @p errors already holds an error about, which are left
 *        out.
 */
void reportUnknownKeys(const std::filesystem::path& file,
                       const toml::table& table,
                       std::string_view prefix,
                       std::span<const std::string_view> known,
                       std::vector<ManifestError>& errors,
                       std::span<const std::string_view> reported = {});

/**
 * @brief Read the array of strings at @p name in @p table, if the table has
 *        one, adding each item that is not a string with text to @p errors.
 */
[[nodiscard]] std::vector<StringField> readStringArray(const std::filesystem::path& file,
                                                       const toml::table& table,
                                                       std::string_view prefix,
                                                       std::string_view name,
                                                       std::vector<ManifestError>& errors);

/**
 * @brief Read an array of strings as readStringArray() does, without the
 *        nodes they came from.
 */
[[nodiscard]] std::vector<std::string> readStrings(const std::filesystem::path& file,
                                                   const toml::table& table,
                                                   std::string_view prefix,
                                                   std::string_view name,
                                                   std::vector<ManifestError>& errors);

/**
 * @brief Read an array of paths as readStringArray() does, adding those
 *        outside @p root to @p errors.
 */
[[nodiscard]] std::vector<std::filesystem::path> readPaths(const std::filesystem::path& file,
                                                           const toml::table& table,
                                                           std::string_view prefix,
                                                           std::string_view name,
                                                           std::string_view root,
                                                           std::vector<ManifestError>& errors);

/**
 * @brief Read the settings @p table holds, adding to @p errors what is wrong
 *        with keys below @p prefix and paths outside @p root.
 */
[[nodiscard]] TargetSettings readSettings(const std::filesystem::path& file,
                                          const toml::table& table,
                                          std::string_view prefix,
                                          std::string_view root,
                                          std::vector<ManifestError>& errors);

/**
 * @brief Read the public table of @p entry, if it has one, adding to
 *        @p errors what is wrong with keys below @p key and paths outside
 *        @p root.
 */
[[nodiscard]] TargetSettings readPublicSettings(const std::filesystem::path& file,
                                                const toml::table& entry,
                                                std::string_view key,
                                                std::string_view root,
                                                std::vector<ManifestError>& errors);

}  // namespace scrap::Project
