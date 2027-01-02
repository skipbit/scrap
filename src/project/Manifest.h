#pragma once

#include "project/LanguageStandard.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace scrap::Project {

/**
 * @brief Kind of artifact a build target produces.
 */
enum class TargetKind : std::uint8_t {
    Executable,
    Library
};

/**
 * @brief What a target adds to the commands that build it, as scrap.toml
 *        writes it.
 */
struct TargetSettings {
    std::vector<std::filesystem::path> includeDirectories;  ///< include-dirs, relative to the project root.
    std::vector<std::string> defines;                       ///< defines, each NAME or NAME=VALUE.
    std::vector<std::string> compileFlags;                  ///< compile-flags, for C and C++ sources.
    std::vector<std::string> cCompileFlags;                 ///< c-compile-flags, for C sources alone.
    std::vector<std::string> cxxCompileFlags;               ///< cpp-compile-flags, for C++ sources alone.
    std::vector<std::string> linkFlags;                     ///< link-flags.

    friend bool operator==(const TargetSettings&, const TargetSettings&) = default;
};

/**
 * @brief A single build target and the source file it starts from.
 *
 * Declared by a [[bin]] or [[lib]] table in scrap.toml, or inferred from the
 * default project layout when the manifest declares none.
 */
struct Target {
    TargetKind kind = TargetKind::Executable;
    std::string name;
    /**
     * The file src names, relative to the project root: an executable's entry
     * point, or a file a library adds; empty for a library that names none.
     */
    std::filesystem::path source;
    /// Settings for this target alone.
    TargetSettings settings{};
    /// Settings for a library and every target that uses it, from [lib.public].
    TargetSettings publicSettings{};
};

/**
 * @brief The [package] table of scrap.toml.
 */
struct Package {
    std::string name;
    std::string version;
    LanguageStandard standard = LanguageStandard::Cxx23;
    CStandard cStandard = CStandard::C17;  ///< The standard of the C sources.
};

/**
 * @brief How a git dependency names the commit it uses.
 */
enum class GitPointKind : std::uint8_t {
    DefaultBranch,  ///< The head of the default branch, as nothing else is named.
    Tag,
    Branch,
    Commit,
};

/**
 * @brief A dependency taken from a git repository.
 */
struct GitSource {
    std::string repository;
    GitPointKind point = GitPointKind::DefaultBranch;
    std::string pointName;  ///< The tag, branch or commit; empty for the default branch.

    friend bool operator==(const GitSource&, const GitSource&) = default;
};

/**
 * @brief A dependency taken from an archive at a URL.
 */
struct UrlSource {
    std::string url;
    std::optional<std::string> sha256;  ///< In lower-case hexadecimal, when the manifest states it.
};

/**
 * @brief A dependency in a directory of this machine.
 */
struct PathSource {
    std::filesystem::path path;  ///< As written: relative to the project root, or absolute.
};

/**
 * @brief Where a dependency comes from.
 */
using DependencySource = std::variant<GitSource, UrlSource, PathSource>;

/**
 * @brief The library a dependency is built as, from
 *        [dependencies.<name>.lib] and its public table.
 */
struct LibraryDefinition {
    std::vector<std::filesystem::path> sources;  ///< Relative to the root of the dependency; nothing below src/ is added.
    TargetSettings settings;                     ///< Settings for the sources of the library alone.
    TargetSettings publicSettings;               ///< Settings for the library and what uses it.

    friend bool operator==(const LibraryDefinition&, const LibraryDefinition&) = default;
};

/**
 * @brief How a dependency is built, when it does not say so itself.
 */
struct DependencyBuild {
    /// Whether build = "cmake" asks CMake to build it whatever else it has.
    bool withCmake = false;
    std::vector<std::string> cmakeLibraries;      ///< libs: what to link of what CMake builds.
    std::vector<std::string> cmakeArguments;      ///< cmake-args: added to the configure step of CMake.
    std::optional<LibraryDefinition> definition;  ///< lib.

    friend bool operator==(const DependencyBuild&, const DependencyBuild&) = default;
};

/**
 * @brief One entry of [dependencies].
 */
struct Dependency {
    std::string name;
    DependencySource source;
    /// Whether the public settings of the dependency also reach what uses this project.
    bool forwardsPublicSettings = false;
    DependencyBuild build;
};

/**
 * @brief The parsed contents of a scrap.toml file.
 *
 * Holds only what the manifest itself states. Filling in targets from the
 * default layout is the job of resolveTargets(), which needs to tell a
 * manifest that declared nothing from one that declared an empty list, so
 * declaresTargets records which of the two it was.
 */
struct Manifest {
    Package package;

    /**
     * Targets the manifest declares, in no particular order: executables come
     * before libraries whatever order they were written in. Build order is
     * derived from what targets depend on, never from this sequence.
     */
    std::vector<Target> targets;

    /**
     * Whether the manifest wrote a [[bin]] or [[lib]] declaration at all.
     * An empty declaration (bin = []) says the project builds nothing, which
     * is a different statement from declaring no targets.
     */
    bool declaresTargets = false;

    /// The entries of [dependencies], in the order of their names.
    std::vector<Dependency> dependencies;

    /// The toolchain [toolchain] name chooses, system or a specifier as written; nothing when it chooses none.
    std::optional<std::string> toolchain;

    /// The style [format] style passes to clang-format as written; nothing when it names none.
    std::optional<std::string> formatStyle;

    /// The checks [check] checks enables, in clang-tidy's notation; nothing when it lists none.
    std::optional<std::string> enabledChecks;
};

}  // namespace scrap::Project
