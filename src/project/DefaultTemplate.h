#pragma once

#include "project/TemplateFile.h"

#include <string_view>
#include <vector>

namespace scrap::Project {

/**
 * @brief The files of the template built into scrap.
 *
 * A manifest naming the package, a src/main.cpp that the default layout
 * turns into an executable of the same name, and the .clang-format and
 * .clang-tidy that scrap format and scrap check follow.
 *
 * @param projectName A name accepted by isValidProjectName().
 * @return Files to create, relative to the project root.
 */
[[nodiscard]] std::vector<TemplateFile> defaultTemplateFiles(std::string_view projectName);

}  // namespace scrap::Project
