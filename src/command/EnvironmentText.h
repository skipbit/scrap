#pragma once

#include "environment/EnvironmentRecord.h"

#include <filesystem>
#include <string>
#include <system_error>

namespace scrap::Command {

/**
 * @brief Describe @p change, a part of the environment that is not what it
 *        was when the project was last built for the same profile.
 *
 * @return Text for standard error: a "warning: ..." line naming what
 *         changed, then a "hint: ..." line telling what it means for the
 *         build, each ending in a newline.
 */
[[nodiscard]] std::string renderBuildEnvironmentChange(const Environment::EnvironmentChange& change);

/**
 * @brief Describe @p change, a version of clang-format that is not the one
 *        scrap format last ran in the project.
 *
 * @return Text for standard error: a "warning: ..." line, then "hint: ..."
 *         lines telling that files may be formatted differently and how to
 *         keep using another clang-format, each ending in a newline.
 */
[[nodiscard]] std::string renderFormatToolChange(const Environment::EnvironmentChange& change);

/**
 * @brief Describe @p change, a version of clang-tidy that is not the one
 *        scrap check last ran in the project, as for renderFormatToolChange().
 */
[[nodiscard]] std::string renderCheckToolChange(const Environment::EnvironmentChange& change);

/**
 * @brief Describe @p record, a record of the environment that could not be
 *        written for @p code.
 *
 * @return Text for standard error: a "warning: ..." line naming the record
 *         and the reason, then "hint: ..." lines telling that a change is
 *         told again until it is recorded and what to look at, each ending
 *         in a newline.
 */
[[nodiscard]] std::string renderUnwrittenEnvironmentRecord(const std::filesystem::path& record, const std::error_code& code);

}  // namespace scrap::Command
