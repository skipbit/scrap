#include "compile/CompilationDatabase.h"

#include "compile/CompileCommand.h"
#include "file/WholeFile.h"
#include "json/JsonText.h"

#include <cstddef>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace scrap::Compile {

namespace {

void appendEntry(std::string& out, const CompileCommand& command)
{
    out += "  {\n    \"directory\": ";
    out += Json::quoted(command.directory.string());
    out += ",\n    \"file\": ";
    out += Json::quoted(command.file.string());
    out += ",\n    \"arguments\": [";
    for (std::size_t index = 0; index < command.arguments.size(); ++index) {
        if (index > 0) {
            out += ", ";
        }
        out += Json::quoted(command.arguments[index]);
    }
    out += "],\n    \"output\": ";
    out += Json::quoted(command.output.string());
    out += "\n  }";
}

}  // anonymous namespace

std::string renderCompilationDatabase(const std::vector<CompileCommand>& commands)
{
    if (commands.empty()) {
        return "[]\n";
    }

    std::string out = "[\n";
    for (std::size_t index = 0; index < commands.size(); ++index) {
        if (index > 0) {
            out += ",\n";
        }
        appendEntry(out, commands[index]);
    }
    out += "\n]\n";
    return out;
}

std::expected<void, DatabaseWriteFailure> writeCompilationDatabase(const std::filesystem::path& buildDirectory,
                                                                   const std::vector<CompileCommand>& commands)
{
    std::error_code ec;
    std::filesystem::create_directories(buildDirectory, ec);
    if (ec) {
        return std::unexpected(DatabaseWriteFailure{ .step = DatabaseWriteStep::CreateDirectory, .path = buildDirectory, .code = ec });
    }

    const std::filesystem::path file = buildDirectory / CompilationDatabaseFileName;
    if (const std::error_code failure = File::replaceFile(file, renderCompilationDatabase(commands))) {
        return std::unexpected(DatabaseWriteFailure{ .step = DatabaseWriteStep::WriteFile, .path = file, .code = failure });
    }
    return {};
}

}  // namespace scrap::Compile
