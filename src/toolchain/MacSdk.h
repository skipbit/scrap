#pragma once

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Toolchain {

/**
 * @brief Where the macOS SDK is, or nothing when it cannot be told.
 */
using SdkPathQuery = std::function<std::optional<std::filesystem::path>()>;

/**
 * @brief Ask xcrun --show-sdk-path where the macOS SDK is.
 *
 * @return The path it prints, without the line end, or nothing when it
 *   cannot be run, fails or prints nothing.
 */
[[nodiscard]] std::optional<std::filesystem::path> askXcrunForSdkPath();

/**
 * @brief The macOS SDK could not be found.
 */
struct SdkNotFound { };

/**
 * @brief What a compiler is given to compile and link against the macOS SDK
 *        on @p platform.
 *
 * The compiler of the system finds the SDK itself, so it is given nothing.
 * The compiler of an installed toolchain does not: on darwin it is given
 * -isysroot and the path @p query tells, unless @p sdkRoot names an SDK,
 * which the compiler then reads itself. Elsewhere it is given nothing.
 * @p query is asked only when it is needed.
 *
 * @param findsSdkItself Whether the compiler finds the SDK without help.
 * @param platform The platform of the host, as the index spells it.
 * @param sdkRoot The SDK the environment names in SDKROOT, or empty.
 * @param query Where to ask for the SDK.
 */
[[nodiscard]] std::expected<std::vector<std::string>, SdkNotFound> sdkArguments(bool findsSdkItself, std::string_view platform, const std::string& sdkRoot, const SdkPathQuery& query);

/**
 * @brief The variables that tell a clang-based tool on @p platform where the
 *        macOS SDK is, each as NAME=value.
 *
 * The compiler of the system finds the SDK itself, and a tool that reads its
 * commands does not. On darwin the tool is given SDKROOT with the path
 * @p query tells, unless @p sdkRoot names an SDK, which the tool inherits.
 * The commands of any other compiler name the SDK with -isysroot, so the tool
 * is given nothing.
 *
 * @param findsSdkItself Whether the compiler finds the SDK without help.
 * @param platform The platform of the host, as the index spells it.
 * @param sdkRoot The SDK the environment names in SDKROOT, or empty.
 * @param query Where to ask for the SDK.
 * @return The variables, or none when the tool needs none or @p query tells no
 *   SDK.
 */
[[nodiscard]] std::vector<std::string> sdkVariables(bool findsSdkItself, std::string_view platform, const std::string& sdkRoot, const SdkPathQuery& query);

/**
 * @brief The version the macOS SDK at @p sdk states of itself, as the
 *        Version of its SDKSettings.json, such as 15.2.
 *
 * @return The version, or nothing when it cannot be read.
 */
[[nodiscard]] std::optional<std::string> sdkVersionAt(const std::filesystem::path& sdk);

/**
 * @brief The version of the macOS SDK a compiler on @p platform compiles
 *        against: the one @p sdkRoot names, or else the one @p query tells.
 *
 * @return The version as sdkVersionAt() tells it, or nothing off darwin,
 *   when no SDK is found or its version cannot be read. @p query is asked
 *   only when @p sdkRoot is empty.
 */
[[nodiscard]] std::optional<std::string> sdkVersion(std::string_view platform, const std::string& sdkRoot, const SdkPathQuery& query);

}  // namespace scrap::Toolchain
