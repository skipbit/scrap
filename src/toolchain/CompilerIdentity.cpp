#include "toolchain/CompilerIdentity.h"

#include "toolchain/CompilerMacros.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace scrap::Toolchain {

namespace {

/**
 * The version spelled by the three macros named.
 */
CompilerVersion versionFrom(std::string_view macros, std::string_view major, std::string_view minor, std::string_view patch)
{
    return CompilerVersion{
        .major = macroNumber(macros, major).value_or(0),
        .minor = macroNumber(macros, minor).value_or(0),
        .patch = macroNumber(macros, patch).value_or(0),
    };
}

/**
 * Ask @p compiler which compiler it is, as it compiles @p language.
 */
CompilerIdentity identifyAs(const std::filesystem::path& compiler, const std::string& language)
{
    const std::optional<std::string> macros = askCompilerMacros(compiler, language, {}, "/dev/null");
    return macros.has_value() ? readCompilerIdentity(*macros) : CompilerIdentity{};
}

}  // anonymous namespace

bool isAtLeast(const CompilerVersion& version, const int major, const int minor, const int patch)
{
    if (version.major != major) {
        return (version.major > major);
    }
    if (version.minor != minor) {
        return (version.minor > minor);
    }
    return (version.patch >= patch);
}

CompilerIdentity readCompilerIdentity(std::string_view predefinedMacros)
{
    const auto clangVersion = [predefinedMacros]() {
        return versionFrom(predefinedMacros, "__clang_major__", "__clang_minor__", "__clang_patchlevel__");
    };
    if (macroValue(predefinedMacros, "__apple_build_version__").has_value()) {
        return CompilerIdentity{ .family = CompilerFamily::AppleClang, .version = clangVersion() };
    }
    if (macroValue(predefinedMacros, "__clang__").has_value()) {
        return CompilerIdentity{ .family = CompilerFamily::Clang, .version = clangVersion() };
    }
    if (macroValue(predefinedMacros, "__GNUC__").has_value()) {
        return CompilerIdentity{ .family = CompilerFamily::Gcc, .version = versionFrom(predefinedMacros, "__GNUC__", "__GNUC_MINOR__", "__GNUC_PATCHLEVEL__") };
    }
    return CompilerIdentity{};
}

CompilerIdentity identifyCompiler(const std::filesystem::path& compiler)
{
    return identifyAs(compiler, "c++");
}

CompilerIdentity identifyCCompiler(const std::filesystem::path& compiler)
{
    return identifyAs(compiler, "c");
}

std::optional<std::string> identityText(const CompilerIdentity& identity)
{
    std::string family;
    switch (identity.family) {
    case CompilerFamily::Gcc:
        family = "gcc";
        break;
    case CompilerFamily::Clang:
        family = "clang";
        break;
    case CompilerFamily::AppleClang:
        family = "apple-clang";
        break;
    case CompilerFamily::Unknown:
        return std::nullopt;
    }
    const CompilerVersion& version = identity.version;
    return family + ' ' + std::to_string(version.major) + '.' + std::to_string(version.minor) + '.' + std::to_string(version.patch);
}

}  // namespace scrap::Toolchain
