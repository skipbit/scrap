#include "command/DependencyWarnings.h"

#include "command/PrintableText.h"
#include "command/ToolOutput.h"
#include "compile/WarningCount.h"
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

bool takeWarnings(BuildWarnings& warnings, const std::string_view output)
{
    const std::string text = printableOutput(output, false);
    const std::size_t count = Compile::countWarnings(text);
    if (count == 0) {
        return false;
    }
    warnings.count += count;
    warnings.text += text;
    if (! text.ends_with('\n')) {
        warnings.text += '\n';
    }
    return true;
}

void reportWarnings(std::ostream& out, const std::filesystem::path& directory, const std::string& name, const BuildWarnings& warnings)
{
    const std::filesystem::path file = directory / WarningsFileName;
    std::error_code ec;
    if (warnings.count == 0) {
        std::filesystem::remove(file, ec);
        return;
    }
    ec = File::replaceFile(file, warnings.text);
    if (ec) {
        out << warnings.text;
    }
    out << "warning: the compiler warned " << warnings.count << (warnings.count == 1 ? " time" : " times") << " in the dependency '" << printableName(name) << "'\n";
    if (ec) {
        out << "note: cannot write them to '" << printablePath(file) << "': " << ec.message() << '\n';
    } else {
        out << "hint: read what it wrote in '" << printablePath(file) << "'\n";
    }
}

}  // namespace scrap::Command
