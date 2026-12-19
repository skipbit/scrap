#pragma once

#include "cmake/CmakeBuild.h"
#include "support/TempDirectory.h"

#include <string>

namespace scrap::CmakeTest {

/**
 * @brief Write a CMake project at @p directory below @p temp that installs
 *        the library x and its header, after running @p commands.
 */
void writeProject(const TestSupport::TempDirectory& temp, const std::string& directory, const std::string& commands = {});

/**
 * @brief The request to build the project at @p source below @p temp with
 *        the tools on PATH, as a copy when @p copied.
 */
[[nodiscard]] Cmake::BuildRequest requestFor(const TestSupport::TempDirectory& temp, const std::string& source, bool copied);

}  // namespace scrap::CmakeTest
