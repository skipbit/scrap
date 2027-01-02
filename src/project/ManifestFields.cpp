#include "project/ManifestFields.h"

#include "project/Manifest.h"
#include "project/ManifestError.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Project {

namespace {

/// Keys the public table of a [[lib]] entry recognises.
constexpr std::array<std::string_view, 6> KnownPublicKeys{ "include-dirs", "defines", "compile-flags", "c-compile-flags", "cpp-compile-flags", "link-flags" };

/**
 * True when @p text holds a character that has no place in a file name.
 */
bool hasControlCharacter(std::string_view text)
{
    return std::ranges::any_of(text, [](const char ch) {
        return (static_cast<unsigned char>(ch) < 0x20);
    });
}

}  // anonymous namespace

SourcePosition toPosition(const toml::source_position& from)
{
    return SourcePosition{ .line = static_cast<std::uint32_t>(from.line), .column = static_cast<std::uint32_t>(from.column) };
}

std::string dotted(std::string_view table, std::string_view key)
{
    std::string joined{ table };
    if (! joined.empty()) {
        joined += '.';
    }
    joined += key;
    return joined;
}

ManifestError errorAt(const std::filesystem::path& file, const toml::node& node, std::string key, std::string message)
{
    return ManifestError{
        .file = file,
        .position = toPosition(node.source().begin),
        .key = std::move(key),
        .message = std::move(message),
        .kind = ManifestErrorKind::Invalid
    };
}

ManifestError errorWithoutPosition(const std::filesystem::path& file, std::string key, std::string message, const ManifestErrorKind kind)
{
    return ManifestError{ .file = file, .position = std::nullopt, .key = std::move(key), .message = std::move(message), .kind = kind };
}

std::expected<toml::table, ManifestError> parseToml(std::string_view text, const std::filesystem::path& file)
{
    toml::parse_result parsed = toml::parse(text);
    if (! parsed) {
        const toml::parse_error& error = parsed.error();
        return std::unexpected(ManifestError{ .file = file, .position = toPosition(error.source().begin), .key = {}, .message = std::string{ error.description() }, .kind = ManifestErrorKind::Invalid });
    }
    return std::move(parsed.table());
}

bool passes(std::expected<void, ManifestError> checked, std::vector<ManifestError>& errors)
{
    if (! checked.has_value()) {
        errors.push_back(std::move(checked.error()));
        return false;
    }
    return true;
}

std::expected<StringField, ManifestError> readString(const std::filesystem::path& file, const toml::node& node, std::string key)
{
    const auto value = node.value<std::string>();
    if (! value.has_value()) {
        return std::unexpected(errorAt(file, node, std::move(key), "must be a string"));
    }
    if (value->empty()) {
        return std::unexpected(errorAt(file, node, std::move(key), "must not be empty"));
    }
    return StringField{ .value = *value, .node = &node };
}

std::expected<StringField, ManifestError> requireString(const std::filesystem::path& file,
                                                        const toml::table& table,
                                                        std::string_view tableName,
                                                        std::string_view key)
{
    const toml::node* node = table.get(key);
    if (node == nullptr) {
        return std::unexpected(errorAt(file, table, dotted(tableName, key), "required key is missing"));
    }
    return readString(file, *node, dotted(tableName, key));
}

std::expected<void, ManifestError> validateName(const std::filesystem::path& file, const StringField& field, std::string key)
{
    if (field.node == nullptr) {
        return {};
    }
    if (field.value == "." || field.value == "..") {
        return std::unexpected(errorAt(file, *field.node, std::move(key), "must not be '.' or '..'"));
    }
    if ((field.value.find('/') != std::string::npos) || (field.value.find('\\') != std::string::npos)) {
        return std::unexpected(errorAt(file, *field.node, std::move(key), "must not contain a path separator"));
    }
    if (hasControlCharacter(field.value)) {
        return std::unexpected(errorAt(file, *field.node, std::move(key), "must not contain a control character"));
    }
    return {};
}

std::expected<void, ManifestError> validatePathInside(const std::filesystem::path& file,
                                                      const StringField& field,
                                                      std::string key,
                                                      std::string_view root)
{
    const std::filesystem::path path{ field.value };
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) {
        return std::unexpected(errorAt(file, *field.node, std::move(key), "must be relative to " + std::string{ root }));
    }
    for (const std::filesystem::path& part : path) {
        if (part == "..") {
            return std::unexpected(errorAt(file, *field.node, std::move(key), "must not leave " + std::string{ root }));
        }
    }
    if (hasControlCharacter(field.value)) {
        return std::unexpected(errorAt(file, *field.node, std::move(key), "must not contain a control character"));
    }
    return {};
}

std::expected<void, ManifestError> rejectUnknownKeys(const std::filesystem::path& file,
                                                     const toml::table& table,
                                                     std::string_view prefix,
                                                     std::span<const std::string_view> known)
{
    std::vector<ManifestError> errors;
    reportUnknownKeys(file, table, prefix, known, errors);
    if (! errors.empty()) {
        return std::unexpected(std::move(errors.front()));
    }
    return {};
}

void reportUnknownKeys(const std::filesystem::path& file,
                       const toml::table& table,
                       std::string_view prefix,
                       std::span<const std::string_view> known,
                       std::vector<ManifestError>& errors,
                       std::span<const std::string_view> reported)
{
    for (const auto& [key, value] : table) {
        const std::string_view name = key.str();
        if (std::ranges::contains(known, name) || std::ranges::contains(reported, name)) {
            continue;
        }

        std::string message = "unknown key; expected one of";
        for (const std::string_view candidate : known) {
            message += ' ';
            message += candidate;
        }
        errors.push_back(errorAt(file, value, dotted(prefix, name), std::move(message)));
    }
}

std::vector<StringField> readStringArray(const std::filesystem::path& file,
                                         const toml::table& table,
                                         std::string_view prefix,
                                         std::string_view name,
                                         std::vector<ManifestError>& errors)
{
    const toml::node* node = table.get(name);
    if (node == nullptr) {
        return {};
    }
    const toml::array* items = node->as_array();
    if (items == nullptr) {
        errors.push_back(errorAt(file, *node, dotted(prefix, name), "must be an array of strings"));
        return {};
    }

    std::vector<StringField> fields;
    fields.reserve(items->size());
    for (const toml::node& item : *items) {
        if (! item.is_string()) {
            errors.push_back(errorAt(file, item, dotted(prefix, name), "must be an array of strings"));
            continue;
        }
        auto field = keep(readString(file, item, dotted(prefix, name)), errors);
        if (! field.has_value()) {
            continue;
        }
        fields.push_back(std::move(*field));
    }
    return fields;
}

std::vector<std::string> readStrings(const std::filesystem::path& file,
                                     const toml::table& table,
                                     std::string_view prefix,
                                     std::string_view name,
                                     std::vector<ManifestError>& errors)
{
    std::vector<std::string> values;
    for (StringField& field : readStringArray(file, table, prefix, name, errors)) {
        values.push_back(std::move(field.value));
    }
    return values;
}

std::vector<std::filesystem::path> readPaths(const std::filesystem::path& file,
                                             const toml::table& table,
                                             std::string_view prefix,
                                             std::string_view name,
                                             std::string_view root,
                                             std::vector<ManifestError>& errors)
{
    std::vector<std::filesystem::path> paths;
    for (const StringField& field : readStringArray(file, table, prefix, name, errors)) {
        if (! passes(validatePathInside(file, field, dotted(prefix, name), root), errors)) {
            continue;
        }
        paths.emplace_back(field.value);
    }
    return paths;
}

TargetSettings readSettings(const std::filesystem::path& file,
                            const toml::table& table,
                            std::string_view prefix,
                            std::string_view root,
                            std::vector<ManifestError>& errors)
{
    return TargetSettings{
        .includeDirectories = readPaths(file, table, prefix, "include-dirs", root, errors),
        .defines = readStrings(file, table, prefix, "defines", errors),
        .compileFlags = readStrings(file, table, prefix, "compile-flags", errors),
        .cCompileFlags = readStrings(file, table, prefix, "c-compile-flags", errors),
        .cxxCompileFlags = readStrings(file, table, prefix, "cpp-compile-flags", errors),
        .linkFlags = readStrings(file, table, prefix, "link-flags", errors),
    };
}

TargetSettings readPublicSettings(const std::filesystem::path& file,
                                  const toml::table& entry,
                                  std::string_view key,
                                  std::string_view root,
                                  std::vector<ManifestError>& errors)
{
    const toml::node* node = entry.get("public");
    if (node == nullptr) {
        return {};
    }
    const std::string prefix = dotted(key, "public");
    const toml::table* table = node->as_table();
    if (table == nullptr) {
        errors.push_back(errorAt(file, *node, prefix, "must be a table"));
        return {};
    }
    reportUnknownKeys(file, *table, prefix, KnownPublicKeys, errors);
    return readSettings(file, *table, prefix, root, errors);
}

}  // namespace scrap::Project
