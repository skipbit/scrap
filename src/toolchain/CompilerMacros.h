#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Toolchain {

/**
 * @brief Ask @p compiler which macros are defined once it has read
 *        @p source, of @p language, with @p arguments.
 *
 * @param compiler The compiler to run.
 * @param language The language, as -x spells it.
 * @param arguments What the compiler is given besides.
 * @param source The source to read, or /dev/null for the macros the compiler
 *        defines itself.
 * @return One "#define NAME VALUE" line per macro, or nothing when the
 *   compiler cannot be run or fails.
 */
[[nodiscard]] std::optional<std::string> askCompilerMacros(const std::filesystem::path& compiler, const std::string& language, const std::vector<std::string>& arguments, const std::filesystem::path& source);

/**
 * @brief The value @p macros gives @p name, or nothing when it does not
 *        define it.
 *
 * @param macros What askCompilerMacros() returned.
 * @param name The macro to look for.
 */
[[nodiscard]] std::optional<std::string_view> macroValue(std::string_view macros, std::string_view name);

/**
 * @brief The number @p macros gives @p name, or nothing when it gives none.
 */
[[nodiscard]] std::optional<int> macroNumber(std::string_view macros, std::string_view name);

}  // namespace scrap::Toolchain
