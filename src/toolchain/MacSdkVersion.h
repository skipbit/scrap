#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Toolchain {

/**
 * @brief The version of the macOS SDK @p macros were defined by.
 *
 * @param macros What askCompilerMacros() returned for a source that includes
 *        Availability.h.
 * @return The version, such as 15.2, or nothing when they name none.
 */
[[nodiscard]] std::optional<std::string> readSdkVersion(std::string_view macros);

/**
 * @brief Ask @p compiler for the version of the macOS SDK it compiles
 *        against when it is given @p arguments.
 *
 * The compiler may be told its SDK by @p arguments, by SDKROOT or by its own
 * configuration, so it is the one that knows.
 *
 * @return The version, such as 15.2, or nothing when the compiler finds no
 *   macOS SDK.
 */
[[nodiscard]] std::optional<std::string> askSdkVersion(const std::filesystem::path& compiler, const std::vector<std::string>& arguments);

}  // namespace scrap::Toolchain
