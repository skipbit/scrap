#include "toolchain/MacSdkVersion.h"

#include "file/WholeFile.h"
#include "file/WorkDirectory.h"
#include "toolchain/CompilerMacros.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace scrap::Toolchain {

namespace {

/// The macro Availability.h defines as the version of its SDK, whichever
/// version of macOS is built for.
constexpr std::string_view SdkVersionMacro = "__MAC_OS_X_VERSION_MAX_ALLOWED";

/// What the compiler reads to define it. The brackets pass over a file of the
/// same name in the directory scrap runs in, which -include would take.
constexpr std::string_view SdkSource = "#include <Availability.h>\n";

/// The number of macOS 10.10, the first written as two digits each of major,
/// minor and patch.
constexpr int SmallestSdkNumber = 101000;

/**
 * The number @p macros give the version of the SDK, or nothing when they give
 * none. It is given as itself or as the name of the macro that holds it.
 */
std::optional<int> sdkNumber(const std::string_view macros)
{
    const std::optional<int> number = macroNumber(macros, SdkVersionMacro);
    if (number.has_value()) {
        return number;
    }
    return macroValue(macros, SdkVersionMacro).and_then([macros](const std::string_view name) {
        return macroNumber(macros, name);
    });
}

}  // anonymous namespace

std::optional<std::string> readSdkVersion(const std::string_view macros)
{
    const std::optional<int> number = sdkNumber(macros);
    if ((! number.has_value()) || (*number < SmallestSdkNumber)) {
        return std::nullopt;
    }
    const int major = *number / 10000;
    const int minor = (*number / 100) % 100;
    const int patch = *number % 100;
    const std::string version = std::to_string(major) + '.' + std::to_string(minor);
    return (patch == 0) ? version : version + '.' + std::to_string(patch);
}

std::optional<std::string> askSdkVersion(const std::filesystem::path& compiler, const std::vector<std::string>& arguments)
{
    std::error_code error;
    const std::filesystem::path temporary = std::filesystem::temp_directory_path(error);
    if (error) {
        return std::nullopt;
    }
    const auto work = File::WorkDirectory::below(temporary, "scrap-sdk");
    if (! work.has_value()) {
        return std::nullopt;
    }
    const std::filesystem::path source = work->path() / "sdk.cpp";
    if (File::writeNewFile(source, SdkSource)) {
        return std::nullopt;
    }
    return askCompilerMacros(compiler, "c++", arguments, source).and_then(readSdkVersion);
}

}  // namespace scrap::Toolchain
