#pragma once

#include "project/Manifest.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Project {

/**
 * @brief How a manifest declares a dependency.
 */
enum class DeclarationForm : std::uint8_t {
    Line,   ///< <name> = { ... }, which takes no table below it.
    Table,  ///< [dependencies.<name>], which [dependencies.<name>.lib] can follow.
};

/**
 * @brief A dependency to declare in a manifest.
 */
struct NewDependency {
    std::string name;
    DependencySource source;  ///< Written as it is.
    bool forwardsPublicSettings = false;
    DeclarationForm form = DeclarationForm::Line;
};

/**
 * @brief The one-based numbers of the first and the last of some lines.
 */
struct LineRange {
    std::size_t first = 0;
    std::size_t last = 0;

    friend bool operator==(const LineRange&, const LineRange&) = default;
};

/**
 * @brief The text of a manifest that a dependency was taken out of.
 */
struct ManifestWithoutDependency {
    std::string text;
    /// The comments that stood right above the dependency, or right below its
    /// table, which the text still has, by their lines in it.
    std::vector<LineRange> commentsKept;
};

/**
 * @brief @p text with @p dependency declared.
 *
 * A line follows the last one that the [dependencies] table holds. A manifest
 * without that table gets one: before its first [dependencies.<name>] table,
 * or else at its end. A table of the dependency itself goes to the end.
 * Everything else stays byte for byte, and the lines added end as those of
 * the manifest do.
 *
 * @param text TOML text of a manifest that declares no dependency of the name.
 * @param dependency What to declare.
 * @return The new text, or nothing when the manifest writes its dependencies
 *         in a form that takes no other one, as dependencies = { ... } does.
 */
[[nodiscard]] std::optional<std::string> withDependency(std::string_view text, const NewDependency& dependency);

/**
 * @brief @p text without the dependency @p name: its line or its tables, with
 *        the comments on and between them.
 *
 * A comment above it, or below its table, may be about something else, so it
 * stays, and is reported. Everything else stays byte for byte, but for an empty line above
 * or below that would be left beside another one or at the end.
 *
 * @param text TOML text of a manifest that declares the dependency @p name.
 * @param name The name of the dependency.
 * @return The new text, or nothing when the manifest declares the dependency
 *         in a form whose lines cannot be taken out, as
 *         dependencies = { ... } does.
 */
[[nodiscard]] std::optional<ManifestWithoutDependency> withoutDependency(std::string_view text, std::string_view name);

}  // namespace scrap::Project
