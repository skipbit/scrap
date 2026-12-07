#pragma once

#include "compile/BuildProfile.h"
#include "compile/CompilePlanner.h"
#include "project/ProjectLoader.h"
#include "tool/ExternalTool.h"

namespace scrap::Command {

struct RuntimeEnvironment;

/**
 * @brief Record the environment a build of @p project for @p profile runs
 *        in, and warn on standard error of each part that changed since the
 *        last build for that profile.
 *
 * The parts are the version of glibc on Linux, the version of the macOS SDK
 * on darwin, and the C++ and C compilers of @p settings when they are those
 * of the system (@p systemCompilers); the version of an installed toolchain
 * is fixed by its name. A part that cannot be told is not recorded.
 */
void noteBuildEnvironment(const RuntimeEnvironment& env,
                          const Project::LoadedProject& project,
                          Compile::BuildProfile profile,
                          const Compile::BuildSettings& settings,
                          bool systemCompilers);

/**
 * @brief Record the version of @p tool scrap format runs in @p project, and
 *        warn on standard error when it changed since it last ran there.
 */
void noteFormatTool(const Project::LoadedProject& project, const Tool::ExternalTool& tool);

/**
 * @brief Record the version of @p tool scrap check runs in @p project, as
 *        noteFormatTool() does.
 */
void noteCheckTool(const Project::LoadedProject& project, const Tool::ExternalTool& tool);

}  // namespace scrap::Command
