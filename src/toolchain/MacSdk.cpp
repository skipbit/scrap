#include "toolchain/MacSdk.h"

#include "file/WholeFile.h"
#include "json/JsonParser.h"
#include "json/JsonValue.h"
#include "process/Subprocess.h"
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

std::optional<std::string> sdkVersionAt(const std::filesystem::path& sdk)
{
    const auto text = File::readWholeFile(sdk / "SDKSettings.json");
    if (! text.has_value()) {
        return std::nullopt;
    }
    const auto settings = Json::parse(*text);
    if (! settings.has_value()) {
        return std::nullopt;
    }
    const std::string* const version = settings->stringMember("Version");
    return (version != nullptr) ? std::optional<std::string>{ *version } : std::nullopt;
}

std::optional<std::string> sdkVersion(std::string_view platform, const std::string& sdkRoot, const SdkPathQuery& query)
{
    if (platform != "darwin") {
        return std::nullopt;
    }
    const std::optional<std::filesystem::path> sdk = sdkRoot.empty() ? query() : std::filesystem::path{ sdkRoot };
    return sdk.and_then(sdkVersionAt);
}

}  // namespace scrap::Toolchain
