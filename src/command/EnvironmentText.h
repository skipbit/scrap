#pragma once

#include "environment/EnvironmentRecord.h"

#include <string>
#include <string_view>

namespace scrap::Command {

/// The version of glibc a build ran on.
inline constexpr std::string_view GlibcItem = "glibc";

/// The version of the macOS SDK a build compiled against.
inline constexpr std::string_view MacSdkItem = "macos-sdk";

/// The C++ compiler of the system a build used, as Toolchain::identityText() tells it.
inline constexpr std::string_view SystemCxxCompilerItem = "cxx-compiler";

/// The C compiler of the system a build used, told as the C++ one.
inline constexpr std::string_view SystemCCompilerItem = "c-compiler";

/**
 * @brief Describe @p change, a part of the environment that is not what it
 *        was when the project was last built for the same profile.
 *
 * @return Text for standard error: a "warning: ..." line naming what
 *         changed, then a "hint: ..." line telling what it means for the
 *         build, each ending in a newline.
 */
[[nodiscard]] std::string renderBuildEnvironmentChange(const Environment::EnvironmentChange& change);

/**
 * @brief Describe @p change, a version of clang-format that is not the one
 *        scrap format last ran in the project.
 *
 * @return Text for standard error: a "warning: ..." line, then "hint: ..."
 *         lines telling that files may be formatted differently and how to
 *         keep using another clang-format, each ending in a newline.
 */
[[nodiscard]] std::string renderFormatToolChange(const Environment::EnvironmentChange& change);

/**
 * @brief Describe @p change, a version of clang-tidy that is not the one
 *        scrap check last ran in the project, as for renderFormatToolChange().
 */
[[nodiscard]] std::string renderCheckToolChange(const Environment::EnvironmentChange& change);

}  // namespace scrap::Command
