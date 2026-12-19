#pragma once

#include "command/ProjectCompiles.h"
#include "compile/BuildProfile.h"
#include "project/ProjectLoader.h"
#include "tool/ExternalTool.h"

namespace scrap::Command {

struct RuntimeEnvironment;

/**
 * @brief Record the environment a build of @p project as planned in
 *        @p compiles runs in, and warn on standard error of each part that
 *        changed since it was last recorded for the profile of
 *        @p compiles.
 *
 * The parts are the version of glibc on Linux, the version of the macOS SDK
 * on darwin, and the C++ and C compilers of @p compiles when they are those
 * of the system; the version of an installed toolchain is fixed by its
 * name. A part that cannot be told keeps its last recorded value. A record
 * that cannot be written is warned of, as its changes are told again.
 */
void noteBuildEnvironment(const RuntimeEnvironment& env,
                          const Project::LoadedProject& project,
                          const ProjectCompiles& compiles);

/**
 * @brief Record the version of @p cmake, which builds dependencies of
 *        @p project for @p profile, beside what noteBuildEnvironment()
 *        records, and warn as it does.
 */
void noteCmake(const Project::LoadedProject& project, Compile::BuildProfile profile, const Tool::ExternalTool& cmake);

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
