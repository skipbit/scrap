#include "command/DependencyWarnings.h"

#include "command/PrintableText.h"
#include "command/ToolOutput.h"
#include "compile/CompilerDiagnostics.h"
#include "file/WholeFile.h"

#include <cstddef>
#include <filesystem>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>

namespace scrap::Command {

namespace {

/// The file, where what a dependency builds is written, that holds its warnings.
constexpr std::string_view WarningsFileName = "warnings.txt";

}  // anonymous namespace

void takeWarnings(BuildWarnings& warnings, const std::string_view output)
{
    const std::string text = printableOutput(output, false);
    const std::size_t count = Compile::countWarnings(text);
    if (count == 0) {
        return;
    }
    warnings.count += count;
    warnings.text += text;
    if (! text.ends_with('\n')) {
        warnings.text += '\n';
    }
}

bool holdsWarnings(const std::string_view output)
{
    return Compile::countWarnings(printableOutput(output, false)) > 0;
}

std::error_code keepWarnings(const std::filesystem::path& file, const BuildWarnings& warnings)
{
    if (warnings.count == 0) {
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
        return {};
    }
    return File::replaceFile(file, warnings.text);
}

std::string renderDependencyWarnings(const std::string_view name, const BuildWarnings& warnings, const std::filesystem::path& file, const std::error_code written)
{
    if (warnings.count == 0) {
        return {};
    }
    std::string text;
    if (written) {
        text += warnings.text;
    }
    text += "warning: building the dependency '" + printableName(name) + "' gave " + std::to_string(warnings.count) + (warnings.count == 1 ? " warning" : " warnings") + "\n";
    if (written) {
        text += "note: cannot write them to '" + printablePath(file) + "': " + written.message() + '\n';
    } else {
        text += "hint: read them in '" + printablePath(file) + "'\n";
    }
    return text;
}

bool areReported(const std::filesystem::path& directory, const BuildWarnings& warnings)
{
    return File::readWholeFile(directory / WarningsFileName).value_or(std::string{}) == warnings.text;
}

void reportWarnings(std::ostream& out, const std::filesystem::path& directory, const std::string& name, const BuildWarnings& warnings)
{
    const std::filesystem::path file = directory / WarningsFileName;
    out << renderDependencyWarnings(name, warnings, file, keepWarnings(file, warnings));
}

}  // namespace scrap::Command
