#include "command/ToolchainDiagnostic.h"

#include "command/Diagnostic.h"
#include "command/PermissionHint.h"
#include "command/PrintableText.h"
#include "toolchain/GlobalConfig.h"
#include "toolchain/GlobalConfigFile.h"
#include "toolchain/InstalledToolchain.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace scrap::Command {

namespace {

constexpr std::string_view SpecifierShape = "<family>[@<version>], such as 'gcc@15'";

/**
 * The report that @p text is no specifier, for @p reason, closed by @p ending
 * after the shape of one.
 */
Diagnostic notASpecifier(std::string_view text, std::string_view reason, std::string_view ending)
{
    std::string message = "'" + printableTypedEcho(text) + "' is not a toolchain specifier: ";
    message += reason;
    std::string hint = "write it as ";
    hint += SpecifierShape;
    hint += ending;
    return { .message = std::move(message), .notes = {}, .hints = { std::move(hint) } };
}

/**
 * A fault in the text of @p file, pointed at as a compiler points at one.
 */
std::string renderFault(const std::filesystem::path& file, const Toolchain::GlobalConfigFault& fault)
{
    std::string text = printablePath(file) + ":" + std::to_string(fault.line) + ":" + std::to_string(fault.column) + ": error: ";
    if (! fault.key.empty()) {
        text += fault.key + ": ";
    }
    text += printableText(fault.message);
    text += "\nhint: fix the file, or remove it to clear the settings it holds\n";
    return text;
}

std::string render(const Toolchain::CannotReadConfig& failure)
{
    return "error: cannot read '" + printablePath(failure.path) + "'\n" + std::string{ PermissionHint };
}

std::string render(const Toolchain::CannotCreateDirectory& failure)
{
    return "error: cannot create '" + printablePath(failure.path) + "': " + failure.code.message() + "\n" + std::string{ PermissionHint };
}

std::string render(const Toolchain::CannotWriteConfig& failure)
{
    return "error: cannot write '" + printablePath(failure.path) + "': " + failure.code.message() + "\n" + std::string{ PermissionHint };
}

Diagnostic describe([[maybe_unused]] const std::string_view specifier, const ToolchainNamedIn namedIn, [[maybe_unused]] const Toolchain::NoToolchainForHost& fault)
{
    return describeNoToolchainForHost(namedIn);
}

Diagnostic describe(const std::string_view specifier, [[maybe_unused]] const ToolchainNamedIn namedIn, const Toolchain::UnusableInstalled& fault)
{
    return describeUnusableInstalled(specifier, fault);
}

Diagnostic describe(const std::string_view specifier, [[maybe_unused]] const ToolchainNamedIn namedIn, [[maybe_unused]] const Toolchain::NotInstalled& fault)
{
    return describeNotInstalled(specifier);
}

Diagnostic describe([[maybe_unused]] const std::string_view specifier, [[maybe_unused]] const ToolchainNamedIn namedIn, const Toolchain::CannotListToolchains& fault)
{
    return describeCannotListToolchains(fault);
}

/**
 * Report a compiler @p variable asked for and cannot be run. The value is
 * echoed through printableEcho(), since the environment can hold any byte
 * and the answer is read in a terminal.
 */
std::string renderUnusableRequest(const std::string_view variable, const std::string_view requested)
{
    std::string text = "error: ";
    text += variable;
    text += " names '";
    text += printableEcho(requested);
    text += "', which cannot be run\n";
    text += "hint: set ";
    text += variable;
    text += " to the path of a compiler, or unset it to search for one\n";
    return text;
}

/**
 * Report a system without a @p language compiler where nothing chose a
 * toolchain, with how to select one of those installed, such as @p example.
 */
std::string renderNoLanguageCompilerWithInstalled(const std::string_view language, const std::string_view example)
{
    std::string rendered = "error: no ";
    rendered += language;
    rendered += " compiler found\nhint: select an installed toolchain with 'scrap toolchain select <toolchain>', such as '";
    rendered += printableText(example);
    rendered += "'\n";
    return rendered;
}

/**
 * The report that an installed toolchain cannot be used, for the reason
 * @p fault gives, with a hint to check permissions when looking at a path was
 * refused.
 */
Diagnostic unusableInstalled(const Toolchain::UnusableInstalled& fault)
{
    Diagnostic diagnostic{ .message = "cannot use the installed toolchain: " + printableText(fault.reason), .notes = {}, .hints = {} };
    if (fault.inaccessible) {
        diagnostic.hints.emplace_back(PermissionAdvice);
    }
    return diagnostic;
}

/**
 * What to do to use the compiler of the system in place of a toolchain named
 * where @p namedIn says.
 */
std::string_view howToUseTheSystemCompiler(const ToolchainNamedIn namedIn)
{
    switch (namedIn) {
    case ToolchainNamedIn::CommandLine:
    case ToolchainNamedIn::GlobalDefault:
        return "run 'scrap toolchain select system' to use the compiler found on the system";
    case ToolchainNamedIn::Variable:
        return "set SCRAP_TOOLCHAIN to system, or unset it, to use the compiler found on the system";
    case ToolchainNamedIn::Project:
        return "set name under [toolchain] in scrap.toml to \"system\" to use the compiler found on the system";
    }
    // Every place is answered above, so a place added without a hint here
    // fails the build rather than being sent to another place's hint.
    std::unreachable();
}

}  // anonymous namespace

Diagnostic describeCannotListToolchains(const Toolchain::CannotListToolchains& fault)
{
    return { .message = "cannot list '" + printablePath(fault.directory) + "': " + fault.code.message(), .notes = {}, .hints = { std::string{ PermissionAdvice } } };
}

Diagnostic describeNotASpecifier(std::string_view text, std::string_view reason)
{
    return notASpecifier(text, reason, ", or as system");
}

Diagnostic describeNotInstallable(std::string_view text, std::string_view reason)
{
    return notASpecifier(text, reason, "");
}

std::string renderToolchainVariableNotASpecifier(std::string_view value, std::string_view reason)
{
    std::string rendered = "error: SCRAP_TOOLCHAIN holds '" + printableTypedEcho(value) + "', which is not a toolchain specifier: ";
    rendered += reason;
    rendered += "\nhint: set it to ";
    rendered += SpecifierShape;
    rendered += ", or to system, or unset it\n";
    return rendered;
}

Diagnostic describeNotInstalled(std::string_view specifier)
{
    const std::string shown = printableText(specifier);
    return { .message = "toolchain '" + shown + "' is not installed", .notes = {}, .hints = { "run 'scrap toolchain install " + shown + "'" } };
}

Diagnostic describeUnusableInstalled(std::string_view specifier, const Toolchain::UnusableInstalled& fault)
{
    Diagnostic diagnostic = unusableInstalled(fault);
    if (! fault.inaccessible) {
        diagnostic.hints.push_back("run 'scrap toolchain install --force " + printableText(specifier) + "'");
    }
    return diagnostic;
}

std::string renderUnusableInstalledWarning(const Toolchain::UnusableInstalled& fault)
{
    return renderAsWarning(unusableInstalled(fault));
}

std::string renderNoCCompilerRecorded(std::string_view specifier, std::string_view reason)
{
    std::string rendered = "error: cannot use the installed toolchain: " + printableText(reason);
    rendered += "\nhint: run 'scrap toolchain install --force ";
    rendered += printableText(specifier);
    rendered += "' if an earlier scrap installed it, or set SCRAP_TOOLCHAIN to system to use the compilers found on the system\n";
    return rendered;
}

Diagnostic describeNoDigestRecorded(const std::string_view name)
{
    const std::string shown = printableText(name);
    return { .message = "the installed toolchain '" + shown + "' has no digest recorded for scrap.lock to fix",
             .notes = {},
             .hints = { "run 'scrap toolchain install --force " + shown + "' to install it again" } };
}

std::string renderFixedNeedsNetwork(const std::string_view name)
{
    std::string rendered = "error: cannot install the toolchain '" + printableText(name);
    rendered += "' that scrap.lock fixes, and --offline forbids using the network\n";
    rendered += "hint: run the command once without --offline to install it\n";
    return rendered;
}

std::string renderIndexNotTheLockedBuild(const std::string_view name, const std::string_view listed, const std::string_view locked)
{
    std::string rendered = "error: the toolchain index lists another build of '" + printableText(name);
    rendered += "' than the one scrap.lock fixes\n";
    rendered += "note: scrap.lock fixes " + printableText(locked) + "\n";
    rendered += "note: the index lists " + printableText(listed) + "\n";
    return rendered;
}

Diagnostic describeNotTheLockedBuild(const std::string_view name, const std::string_view installed, const std::string_view locked, const bool canBeInstalled)
{
    const std::string shown = printableText(name);
    std::string hint = canBeInstalled ? "run 'scrap toolchain install --force " + shown + "' to install the one scrap.lock fixes"
                                      : "run 'scrap update --toolchain' to move scrap.lock to the newest installed version scrap.toml names, or 'scrap toolchain update' first if scrap.lock is newer than the saved index";
    return { .message = "the installed toolchain '" + shown + "' is not the build scrap.lock fixes",
             .notes = { "scrap.lock fixes " + printableText(locked), printableText(installed) + " is installed" },
             .hints = { std::move(hint) } };
}

Diagnostic describeNoToolchainForHost()
{
    return { .message = "no toolchain is built for this host", .notes = {}, .hints = {} };
}

Diagnostic describeNoToolchainForHost(const ToolchainNamedIn namedIn)
{
    Diagnostic diagnostic = describeNoToolchainForHost();
    diagnostic.hints.emplace_back(howToUseTheSystemCompiler(namedIn));
    return diagnostic;
}

Diagnostic describeInstalledToolchainFault(const std::string_view specifier, const ToolchainNamedIn namedIn, const Toolchain::InstalledToolchainFault& fault)
{
    return std::visit([specifier, namedIn](const auto& alternative) -> Diagnostic {
        return describe(specifier, namedIn, alternative);
    }, fault);
}

Diagnostic describeNoScrapHome()
{
    return { .message = "cannot tell where to keep toolchains: SCRAP_HOME and HOME are both unset",
             .notes = {},
             .hints = { "set SCRAP_HOME to the directory to keep them in, and run the command again" } };
}

std::string renderGlobalConfigFileError(const std::filesystem::path& file, const Toolchain::GlobalConfigFileError& error)
{
    return std::visit(
        [&file](const auto& alternative) -> std::string {
        if constexpr (std::is_same_v<std::decay_t<decltype(alternative)>, Toolchain::GlobalConfigFault>) {
            return renderFault(file, alternative);
        } else {
            return render(alternative);
        }
    },
        error);
}

std::string renderUnselected(const std::string_view name)
{
    return "Unselected '" + printableText(name) + "'; no toolchain is selected globally\n";
}

std::string renderNoCompilerFound()
{
    return "error: no C++ compiler found\n"
           "hint: install a C++ compiler, or set CXX to the one to use\n";
}

std::string renderUnusableCompilerRequest(const std::string_view requested)
{
    return renderUnusableRequest("CXX", requested);
}

std::string renderNoCCompilerFound()
{
    return "error: no C compiler found\n"
           "hint: install a C compiler, or set CC to the one to use\n";
}

std::string renderUnusableCCompilerRequest(const std::string_view requested)
{
    return renderUnusableRequest("CC", requested);
}

std::string renderNoCompilerWithInstalled(const std::string_view example)
{
    return renderNoLanguageCompilerWithInstalled("C++", example);
}

std::string renderNoCCompilerWithInstalled(const std::string_view example)
{
    return renderNoLanguageCompilerWithInstalled("C", example);
}

std::string asWarning(std::string rendered)
{
    constexpr std::string_view Error = "error: ";
    if (const auto at = rendered.find(Error); at != std::string::npos) {
        rendered.replace(at, Error.size(), "warning: ");
    }
    return rendered;
}

}  // namespace scrap::Command
