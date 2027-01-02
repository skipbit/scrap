#pragma once

#include "project/Manifest.h"
#include "project/ManifestError.h"

#include <toml++/toml.hpp>

#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

namespace scrap::Project {

/// The keys that say how a dependency is built.
inline constexpr std::array<std::string_view, 4> DependencyBuildKeys{ "build", "libs", "cmake-args", "lib" };

/**
 * @brief Read how a dependency is built from the keys of @p table that
 *        DependencyBuildKeys lists: build, libs and cmake-args for CMake, or
 *        lib, which lists the sources relative to the root of the dependency.
 *
 * A lib table beside build = "cmake" is reported, as CMake would build the
 * dependency anyway, and so are libs and cmake-args beside a lib table, as
 * scrap builds that itself.
 *
 * @param file Path reported in errors.
 * @param prefix Dotted prefix for reported keys; empty at the top level.
 * @param errors What is wrong is added here, in the order the keys are read.
 * @return What could be read.
 */
[[nodiscard]] DependencyBuild readDependencyBuild(const std::filesystem::path& file,
                                                  const toml::table& table,
                                                  std::string_view prefix,
                                                  std::vector<ManifestError>& errors);

}  // namespace scrap::Project
