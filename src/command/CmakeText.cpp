#include "command/CmakeText.h"

#include "cmake/CmakeBuild.h"
#include "cmake/InstalledLibraries.h"
#include "command/PrintableText.h"
#include "command/ProgressLine.h"
#include "command/ToolOutput.h"
#include "command/ToolText.h"
#include "compile/CompilerDiagnostics.h"
#include "tool/ExternalTool.h"

#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * "error: cannot build the dependency '<name>': " for @p dependency.
 */
std::string cannotBuild(const std::string_view dependency)
{
    return "error: cannot build the dependency '" + printableName(dependency) + "': ";
}

/**
 * What a build does in @p phase.
 */
std::string_view describe(const Cmake::BuildPhase phase)
{
    switch (phase) {
    case Cmake::BuildPhase::Configure:
        return "configure";
    case Cmake::BuildPhase::Build:
        return "build";
    case Cmake::BuildPhase::Install:
        return "install";
    }
    std::unreachable();
}

/**
 * The names of the warnings @p failed stopped at, when a build did at
 * warnings its compiler made errors of.
 */
std::vector<std::string> warningsStoppedAt(const Cmake::CmakeFailed& failed)
{
    const auto* const exited = std::get_if<Tool::ToolFailed>(&failed.failure);
    if ((failed.phase != Cmake::BuildPhase::Build) || (exited == nullptr)) {
        return {};
    }
    return Compile::warningsMadeErrors(printableOutput(exited->output, false));
}

/**
 * The hint on a build that failed, which stopped at @p warnings if any.
 */
std::string cmakeArgsHint(const std::string_view dependency, const std::vector<std::string>& warnings)
{
    const std::string table = "[dependencies." + printableName(dependency) + "]";
    if (warnings.empty()) {
        return "hint: see what CMake reported above; cmake-args in " + table + " gives it options of the dependency\n";
    }
    std::string hint = "hint: the dependency makes errors of warnings; have them stay warnings with cmake-args = [\"-DCMAKE_CXX_FLAGS=";
    std::string_view separator;
    for (const std::string& warning : warnings) {
        hint += separator;
        hint += "-Wno-error=" + warning;
        separator = " ";
    }
    hint += "\"] in " + table + ", or CMAKE_C_FLAGS for C sources, or with an option of the dependency\n";
    return hint;
}

std::string render(const std::string_view dependency, const Tool::ExternalTool& cmake, const Cmake::CmakeFailed& failed, const bool offline)
{
    std::string heading = "error: failed to ";
    heading += describe(failed.phase);
    heading += " the dependency '";
    heading += printableName(dependency);
    heading += "' with CMake";
    std::string text = renderToolFailure(cmake, heading, failed.failure);
    text += cmakeArgsHint(dependency, warningsStoppedAt(failed));
    if (offline) {
        text += "hint: --offline keeps what the dependency fetches with FetchContent from the network; build once without it to fetch that\n";
    }
    return text;
}

std::string render(const std::string_view dependency, [[maybe_unused]] const Tool::ExternalTool& cmake, const Cmake::NotPrepared& failed, [[maybe_unused]] const bool offline)
{
    return cannotBuild(dependency) + "cannot write '" + printablePath(failed.path) + "': " + failed.reason + "\nhint: check that the project directory can be written and has room\n";
}

}  // anonymous namespace

std::string renderNoCmake(const std::string_view dependency)
{
    return cannotBuild(dependency) + "there is no cmake command on PATH\nhint: install CMake from https://cmake.org/download/ or with the package manager of the system, and run the command again\n";
}

std::string renderNoBuildProgram(const std::string_view dependency)
{
    return cannotBuild(dependency) + "there is no ninja or make command on PATH for CMake to build with\nhint: install Ninja or Make, and run the command again\n";
}

std::string renderCmakeBuilding(const std::string_view dependency)
{
    return alignedVerb("Building") + ' ' + printableName(dependency) + " with CMake\n";
}

std::string renderCmakeFailure(const std::string_view dependency, const Tool::ExternalTool& cmake, const Cmake::BuildFailure& failure, const bool offline)
{
    return std::visit([&](const auto& alternative) {
        return render(dependency, cmake, alternative, offline);
    }, failure);
}

std::string renderLibraryNotInstalled(const std::string_view dependency, const Cmake::LibraryNotInstalled& missing)
{
    const std::string name = printableName(dependency);
    std::string text = "error: the dependency '" + name + "' installed no static library '" + printableName(missing.name) + "'\n";
    text += missing.installed.empty() ? "note: it installed none" : "note: it installed";
    std::string_view separator = " ";
    for (const std::string& installed : missing.installed) {
        text += separator;
        text += '\'' + printableName(installed) + '\'';
        separator = ", ";
    }
    text += "\nhint: list in libs of [dependencies." + name + "] the names of static libraries it installs\n";
    return text;
}

}  // namespace scrap::Command
