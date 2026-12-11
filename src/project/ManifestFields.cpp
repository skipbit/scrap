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
    joined += '.';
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

ManifestError errorWithoutPosition(const std::filesystem::path& file, std::string key, std::string message)
{
    return ManifestError{
        .file = file, .position = std::nullopt, .key = std::move(key), .message = std::move(message), .kind = ManifestErrorKind::Invalid
    };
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
    for (const auto& [key, value] : table) {
        const std::string_view name = key.str();
        if (std::ranges::find(known, name) != known.end()) {
            continue;
        }

        std::string message = "unknown key; expected one of";
        for (const std::string_view candidate : known) {
            message += ' ';
            message += candidate;
        }
        std::string reported = prefix.empty() ? std::string{ name } : dotted(prefix, name);
        return std::unexpected(errorAt(file, value, std::move(reported), std::move(message)));
    }
    return {};
}

std::expected<std::vector<StringField>, ManifestError> readStringArray(const std::filesystem::path& file,
                                                                       const toml::table& table,
                                                                       std::string_view prefix,
                                                                       std::string_view name)
{
    const toml::node* node = table.get(name);
    if (node == nullptr) {
        return std::vector<StringField>{};
    }
    const toml::array* items = node->as_array();
    if (items == nullptr) {
        return std::unexpected(errorAt(file, *node, dotted(prefix, name), "must be an array of strings"));
    }

    std::vector<StringField> fields;
    fields.reserve(items->size());
    for (const toml::node& item : *items) {
        if (! item.is_string()) {
            return std::unexpected(errorAt(file, item, dotted(prefix, name), "must be an array of strings"));
        }
        auto field = readString(file, item, dotted(prefix, name));
        if (! field.has_value()) {
            return std::unexpected(field.error());
        }
        fields.push_back(std::move(*field));
    }
    return fields;
}

std::expected<std::vector<std::string>, ManifestError> readStrings(const std::filesystem::path& file,
                                                                   const toml::table& table,
                                                                   std::string_view prefix,
                                                                   std::string_view name)
{
    auto fields = readStringArray(file, table, prefix, name);
    if (! fields.has_value()) {
        return std::unexpected(fields.error());
    }
    std::vector<std::string> values;
    values.reserve(fields->size());
    for (StringField& field : *fields) {
        values.push_back(std::move(field.value));
    }
    return values;
}

std::expected<TargetSettings, ManifestError> parseSettings(const std::filesystem::path& file,
                                                           const toml::table& table,
                                                           std::string_view prefix,
                                                           std::string_view root)
{
    TargetSettings settings;

    auto includeDirectories = readStringArray(file, table, prefix, "include-dirs");
    if (! includeDirectories.has_value()) {
        return std::unexpected(includeDirectories.error());
    }
    for (const StringField& field : *includeDirectories) {
        if (auto valid = validatePathInside(file, field, dotted(prefix, "include-dirs"), root); ! valid.has_value()) {
            return std::unexpected(valid.error());
        }
        settings.includeDirectories.emplace_back(field.value);
    }

    auto defines = readStrings(file, table, prefix, "defines");
    if (! defines.has_value()) {
        return std::unexpected(defines.error());
    }
    settings.defines = std::move(*defines);
    auto compileFlags = readStrings(file, table, prefix, "compile-flags");
    if (! compileFlags.has_value()) {
        return std::unexpected(compileFlags.error());
    }
    settings.compileFlags = std::move(*compileFlags);
    auto cCompileFlags = readStrings(file, table, prefix, "c-compile-flags");
    if (! cCompileFlags.has_value()) {
        return std::unexpected(cCompileFlags.error());
    }
    settings.cCompileFlags = std::move(*cCompileFlags);
    auto cxxCompileFlags = readStrings(file, table, prefix, "cpp-compile-flags");
    if (! cxxCompileFlags.has_value()) {
        return std::unexpected(cxxCompileFlags.error());
    }
    settings.cxxCompileFlags = std::move(*cxxCompileFlags);
    auto linkFlags = readStrings(file, table, prefix, "link-flags");
    if (! linkFlags.has_value()) {
        return std::unexpected(linkFlags.error());
    }
    settings.linkFlags = std::move(*linkFlags);
    return settings;
}

std::expected<TargetSettings, ManifestError> parsePublicSettings(const std::filesystem::path& file,
                                                                 const toml::table& entry,
                                                                 std::string_view key,
                                                                 std::string_view root)
{
    const toml::node* node = entry.get("public");
    if (node == nullptr) {
        return TargetSettings{};
    }
    const std::string prefix = dotted(key, "public");
    const toml::table* table = node->as_table();
    if (table == nullptr) {
        return std::unexpected(errorAt(file, *node, prefix, "must be a table"));
    }
    if (auto known = rejectUnknownKeys(file, *table, prefix, KnownPublicKeys); ! known.has_value()) {
        return std::unexpected(known.error());
    }
    return parseSettings(file, *table, prefix, root);
}

}  // namespace scrap::Project
