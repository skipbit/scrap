#pragma once

#include "cmake/CmakeBuild.h"
#include "cmake/InstalledLibraries.h"
#include "tool/ExternalTool.h"

#include <string>
#include <string_view>

namespace scrap::Command {

/**
 * @brief Say that @p dependency needs CMake, which is not on PATH, and how to
 *        go on.
 */
[[nodiscard]] std::string renderNoCmake(std::string_view dependency);

/**
 * @brief Say that @p dependency needs a program CMake builds with, and none
 *        is on PATH, and how to go on.
 */
[[nodiscard]] std::string renderNoBuildProgram(std::string_view dependency);

/**
 * @brief The line written before CMake builds @p dependency.
 */
[[nodiscard]] std::string renderCmakeBuilding(std::string_view dependency);

/**
 * @brief Describe why @p cmake did not build @p dependency, with what it
 *        wrote, and how to go on, which may be without --offline when
 *        @p offline is true. A build that stopped at warnings made errors is
 *        told the arguments that have them stay warnings.
 */
[[nodiscard]] std::string renderCmakeFailure(std::string_view dependency, const Tool::ExternalTool& cmake, const Cmake::BuildFailure& failure, bool offline);

/**
 * @brief Say that a name in the libs of @p dependency is no static library
 *        it installed, with the names that are.
 */
[[nodiscard]] std::string renderLibraryNotInstalled(std::string_view dependency, const Cmake::LibraryNotInstalled& missing);

}  // namespace scrap::Command
