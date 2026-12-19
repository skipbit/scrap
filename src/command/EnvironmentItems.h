#pragma once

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

/// The version of CMake that built the dependencies it builds.
inline constexpr std::string_view CmakeItem = "cmake";

}  // namespace scrap::Command
