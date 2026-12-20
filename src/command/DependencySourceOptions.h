#pragma once

#include "project/Manifest.h"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace scrap::Command {

struct ParsedOptions;

/// The options that name where a dependency comes from, of which a command takes one.
inline constexpr std::string_view GitOption = "git";
inline constexpr std::string_view UrlOption = "url";
inline constexpr std::string_view PathOption = "path";

/// The options that name the commit of a git repository, of which a command takes one at most.
inline constexpr std::string_view TagOption = "tag";
inline constexpr std::string_view BranchOption = "branch";
inline constexpr std::string_view RevOption = "rev";

/// The flag that has the public settings of a dependency reach what uses the project.
inline constexpr std::string_view PublicOption = "public";

/**
 * @brief The source of a dependency that the options of a command name.
 *
 * @return The source, each value as it was typed, or what the command line
 *         lacks or has too much of, as text for standard error.
 */
[[nodiscard]] std::expected<Project::DependencySource, std::string> requestedSource(const ParsedOptions& options);

/**
 * @brief @p source as a manifest in @p projectRoot writes it.
 *
 * A relative path, typed in @p workingDirectory, becomes relative to the
 * project root.
 */
[[nodiscard]] Project::DependencySource sourceFrom(Project::DependencySource source,
                                                   const std::filesystem::path& workingDirectory,
                                                   const std::filesystem::path& projectRoot);

}  // namespace scrap::Command
