#include "command/EnvironmentText.h"

#include "command/EnvironmentItems.h"
#include "command/PrintableText.h"
#include "command/WriteFailureHint.h"
#include "environment/EnvironmentRecord.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace scrap::Command {

namespace {

/**
 * The warning that @p subject is now the value @p change holds and was the
 * one before @p when, prefixing each value with @p unit.
 */
std::string changedLine(const Environment::EnvironmentChange& change, const std::string_view subject, const std::string_view unit, const std::string_view when)
{
    std::string text = "warning: ";
    text += subject;
    text += " is ";
    text += unit;
    text += printableText(change.after);
    text += ", but was ";
    text += unit;
    text += printableText(change.before);
    text += ' ';
    text += when;
    text += '\n';
    return text;
}

/// When a build record was written.
constexpr std::string_view LastBuilt = "when this project was last built";

/// When a compiler of the system was recorded, which a build with an installed toolchain leaves as it is.
constexpr std::string_view LastBuiltBySystem = "when the compilers of the system last built this project";

/// When CMake was recorded, which a build without a dependency it builds leaves as it is.
constexpr std::string_view LastBuiltWithCmake = "when it last built a dependency of this project";

/**
 * The warning and hints of @p change, a version of the tool it names that
 * scrap @p command last ran in the project, with @p difference telling what
 * may come out otherwise.
 */
std::string toolChange(const Environment::EnvironmentChange& change, const std::string_view command, const std::string_view difference)
{
    const std::string tool = printableText(change.name);
    std::string text = changedLine(change, tool, {}, "when 'scrap " + std::string{ command } + "' last ran here");
    text += "hint: ";
    text += difference;
    text += "\nhint: scrap runs the first " + tool + " on PATH; to keep using another, put it first on PATH\n";
    return text;
}

}  // anonymous namespace

std::string renderBuildEnvironmentChange(const Environment::EnvironmentChange& change)
{
    if (change.name == GlibcItem) {
        return changedLine(change, "the C library", "glibc ", LastBuilt) + "hint: a program built now may need glibc " + printableText(change.after) + " or newer where it runs\n";
    }
    if (change.name == MacSdkItem) {
        return changedLine(change, "the macOS SDK", {}, LastBuilt) + "hint: the sources that read its headers are compiled again\n";
    }
    if (change.name == SystemCxxCompilerItem) {
        return changedLine(change, "the compiler of the system", {}, LastBuiltBySystem) + "hint: the sources are compiled again with it\n";
    }
    if (change.name == SystemCCompilerItem) {
        return changedLine(change, "the C compiler of the system", {}, LastBuiltBySystem) + "hint: the C sources are compiled again with it\n";
    }
    if (change.name == CmakeItem) {
        return changedLine(change, "CMake", {}, LastBuiltWithCmake) + "hint: the dependencies it builds are built again with it\n";
    }
    return changedLine(change, printableText(change.name), {}, LastBuilt);
}

std::string renderFormatToolChange(const Environment::EnvironmentChange& change)
{
    return toolChange(change, "format", "files may be formatted differently; review what it changes");
}

std::string renderCheckToolChange(const Environment::EnvironmentChange& change)
{
    return toolChange(change, "check", "what it reports may differ");
}

std::string renderUnwrittenEnvironmentRecord(const std::filesystem::path& record, const std::error_code& code)
{
    std::string text = "warning: cannot record the environment in '" + printablePath(record) + "': " + code.message() + '\n';
    text += "hint: until it is recorded, a change is told again on every run\n";
    text += sharedWriteHint(code).value_or("hint: check that the project directory can be written\n");
    return text;
}

}  // namespace scrap::Command
