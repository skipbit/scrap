#include "cmake/ToolchainFile.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Cmake {

namespace {

/**
 * @p text as a quoted argument of the CMake language that stands for it.
 */
std::string cmakeArgument(const std::string_view text)
{
    std::string argument{ '"' };
    for (const char c : text) {
        if ((c == '\\') || (c == '"') || (c == '$')) {
            argument += '\\';
        }
        argument += c;
    }
    argument += '"';
    return argument;
}

/**
 * @p argument as a word of a SHELL: option, which CMake splits as a Unix
 * shell does, with what a generator expression reads written as one.
 */
std::string shellWord(const std::string_view argument)
{
    std::string word{ '\'' };
    for (const char c : argument) {
        switch (c) {
        case '\'':
            word += R"('\'')";
            break;
        case '>':
            word += "$<ANGLE-R>";
            break;
        case ',':
            word += "$<COMMA>";
            break;
        default:
            word += c;
        }
    }
    word += '\'';
    return word;
}

/**
 * The SHELL: option that gives @p arguments, kept together and in order, as
 * CMake drops an option it has seen before.
 */
std::string shellOption(const std::vector<std::string>& arguments)
{
    std::string option = "SHELL:";
    for (const std::string& argument : arguments) {
        if (! option.ends_with(':')) {
            option += ' ';
        }
        option += shellWord(argument);
    }
    return option;
}

/**
 * The command that sets @p variable to the program at @p path.
 */
std::string setProgram(const std::string_view variable, const std::filesystem::path& path)
{
    return "set(" + std::string{ variable } + " " + cmakeArgument(path.string()) + ")\n";
}

/**
 * The command that gives @p arguments to every compile of @p language, or
 * nothing without any.
 */
std::string compileOptions(const std::string_view language, const std::vector<std::string>& arguments)
{
    if (arguments.empty()) {
        return {};
    }
    return "add_compile_options(" + cmakeArgument("$<$<COMPILE_LANGUAGE:" + std::string{ language } + ">:" + shellOption(arguments) + ">") + ")\n";
}

/**
 * The command that gives every link what @p tools ask for, or nothing when
 * they ask for nothing.
 */
std::string linkOptions(const BuildTools& tools)
{
    std::vector<std::string> arguments;
    for (const std::filesystem::path& directory : tools.runtimeLibraryDirectories) {
        arguments.insert(arguments.end(), { "-L", directory.string(), "-Xlinker", "-rpath", "-Xlinker", directory.string() });
    }
    arguments.insert(arguments.end(), tools.linkArguments.begin(), tools.linkArguments.end());
    return arguments.empty() ? std::string{} : "add_link_options(" + cmakeArgument(shellOption(arguments)) + ")\n";
}

/**
 * The commands that keep FetchContent from the network while
 * OfflineVariable is set. CMake keeps the setting in its cache, so it is
 * taken back once the variable is not set; one the project was configured
 * with is left as it is.
 */
std::string offlineSetting()
{
    return "if(DEFINED ENV{" + std::string{ OfflineVariable } + "})\n"
                                                                "    if(NOT FETCHCONTENT_FULLY_DISCONNECTED)\n"
                                                                "        set(FETCHCONTENT_FULLY_DISCONNECTED ON CACHE BOOL \"\" FORCE)\n"
                                                                "        set(SCRAP_DISCONNECTED ON CACHE INTERNAL \"\")\n"
                                                                "    endif()\n"
                                                                "elseif(SCRAP_DISCONNECTED)\n"
                                                                "    unset(FETCHCONTENT_FULLY_DISCONNECTED CACHE)\n"
                                                                "    unset(SCRAP_DISCONNECTED CACHE)\n"
                                                                "endif()\n";
}

}  // anonymous namespace

std::string renderToolchainFile(const BuildTools& tools)
{
    std::string text = setProgram("CMAKE_C_COMPILER", tools.cCompiler);
    text += setProgram("CMAKE_CXX_COMPILER", tools.cxxCompiler);
    text += "set(CMAKE_AR " + cmakeArgument(tools.archiver.string()) + " CACHE FILEPATH \"\")\n";
    text += compileOptions("C", tools.cArguments);
    text += compileOptions("CXX", tools.cxxArguments);
    text += linkOptions(tools);
    text += offlineSetting();
    return text;
}

}  // namespace scrap::Cmake
