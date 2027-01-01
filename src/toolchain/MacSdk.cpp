#include "toolchain/MacSdk.h"

#include "process/Subprocess.h"
#include "toolchain/CompilerMacros.h"
#include "toolchain/ProgramAnswer.h"

#include <chrono>
#include <cstddef>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Toolchain {

namespace {

/// How long xcrun may take; it looks the SDK up rather than build anything.
constexpr std::chrono::seconds XcrunTimeout{ 60 };

/// The most xcrun is read for; a path is far shorter.
constexpr std::size_t XcrunOutputLimit = 4096;

/// The macro Availability.h defines as the version of its SDK, whichever
/// version of macOS is built for.
constexpr std::string_view SdkVersionMacro = "__MAC_OS_X_VERSION_MAX_ALLOWED";

/// The number of macOS 10.10, the first written as two digits each of major,
/// minor and patch.
constexpr int SmallestSdkNumber = 101000;

/**
 * The number @p macros give the version of the SDK, or 0 when they give none.
 * It is given as itself or as the name of the macro that holds it.
 */
int sdkNumber(const std::string_view macros)
{
    const int number = macroNumber(macros, SdkVersionMacro);
    if (number != 0) {
        return number;
    }
    const auto name = macroValue(macros, SdkVersionMacro);
    return name.has_value() ? macroNumber(macros, *name) : 0;
}

}  // anonymous namespace

std::optional<std::filesystem::path> askXcrunForSdkPath()
{
    const std::vector<std::string> arguments{ "/usr/bin/xcrun", "--show-sdk-path" };
    const auto answer = askProgram(arguments, { .workingDirectory = {}, .capture = Process::OutputCapture::StandardOutput, .group = Process::ProcessGroup::Caller, .timeout = XcrunTimeout, .outputLimit = XcrunOutputLimit, .environment = {} });
    if (! answer.has_value()) {
        return std::nullopt;
    }
    return std::filesystem::path{ *answer };
}

std::expected<std::vector<std::string>, SdkNotFound> sdkArguments(bool findsSdkItself, std::string_view platform, const std::string& sdkRoot, const SdkPathQuery& query)
{
    if (findsSdkItself || (platform != "darwin") || (! sdkRoot.empty())) {
        return std::vector<std::string>{};
    }
    const std::optional<std::filesystem::path> sdk = query();
    if (! sdk.has_value()) {
        return std::unexpected(SdkNotFound{});
    }
    return std::vector<std::string>{ "-isysroot", sdk->string() };
}

std::vector<std::string> sdkVariables(bool findsSdkItself, std::string_view platform, const std::string& sdkRoot, const SdkPathQuery& query)
{
    if ((! findsSdkItself) || (platform != "darwin") || (! sdkRoot.empty())) {
        return {};
    }
    const std::optional<std::filesystem::path> sdk = query();
    if (! sdk.has_value()) {
        return {};
    }
    return { "SDKROOT=" + sdk->string() };
}

std::optional<std::string> readSdkVersion(const std::string_view macros)
{
    const int number = sdkNumber(macros);
    if (number < SmallestSdkNumber) {
        return std::nullopt;
    }
    const int major = number / 10000;
    const int minor = (number / 100) % 100;
    const int patch = number % 100;
    const std::string version = std::to_string(major) + '.' + std::to_string(minor);
    return (patch == 0) ? version : version + '.' + std::to_string(patch);
}

std::optional<std::string> askSdkVersion(const std::filesystem::path& compiler, const std::vector<std::string>& arguments)
{
    std::vector<std::string> given = arguments;
    given.insert(given.end(), { "-include", "Availability.h" });
    return askCompilerMacros(compiler, "c++", given).and_then(readSdkVersion);
}

}  // namespace scrap::Toolchain
