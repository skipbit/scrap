#include "toolchain/CompilerMacros.h"

#include "process/Subprocess.h"

#include <charconv>
#include <cstddef>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Toolchain {

namespace {

constexpr std::string_view DefinePrefix = "#define ";

}  // anonymous namespace

std::optional<std::string> askCompilerMacros(const std::filesystem::path& compiler, const std::string& language, const std::vector<std::string>& arguments, const std::filesystem::path& source)
{
    std::vector<std::string> command{ compiler.string() };
    command.insert(command.end(), arguments.begin(), arguments.end());
    command.insert(command.end(), { "-dM", "-E", "-x", language, source.string() });
    auto completion = Process::runProgram(command, { .workingDirectory = {}, .capture = Process::OutputCapture::StandardOutput, .group = Process::ProcessGroup::Caller, .timeout = std::nullopt, .outputLimit = std::nullopt, .environment = {} });
    if ((! completion.has_value()) || (completion->exitCode != 0)) {
        return std::nullopt;
    }
    return std::move(completion->output);
}

std::optional<std::string_view> macroValue(std::string_view macros, std::string_view name)
{
    std::size_t start = 0;
    while (start < macros.size()) {
        std::size_t end = macros.find('\n', start);
        if (end == std::string_view::npos) {
            end = macros.size();
        }
        std::string_view line = macros.substr(start, end - start);
        start = end + 1;

        if (! line.starts_with(DefinePrefix)) {
            continue;
        }
        line.remove_prefix(DefinePrefix.size());
        if (line.starts_with(name) && (line.size() > name.size()) && (line[name.size()] == ' ')) {
            return line.substr(name.size() + 1);
        }
    }
    return std::nullopt;
}

std::optional<int> macroNumber(std::string_view macros, std::string_view name)
{
    const auto value = macroValue(macros, name);
    if (! value.has_value()) {
        return std::nullopt;
    }
    int number = 0;
    if (std::from_chars(value->data(), value->data() + value->size(), number).ec != std::errc{}) {
        return std::nullopt;
    }
    return number;
}

}  // namespace scrap::Toolchain
