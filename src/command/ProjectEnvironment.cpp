#include "command/ProjectEnvironment.h"

#include "build/BuildOutput.h"
#include "command/EnvironmentItems.h"
#include "command/EnvironmentText.h"
#include "command/ProjectCompiles.h"
#include "command/RuntimeEnvironment.h"
#include "compile/BuildProfile.h"
#include "compile/CompilePlanner.h"
#include "environment/EnvironmentRecord.h"
#include "environment/EnvironmentRecordFile.h"
#include "project/ProjectLoader.h"
#include "tool/ExternalTool.h"
#include "toolchain/CompilerIdentity.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/HostGlibc.h"
#include "toolchain/MacSdk.h"
#include "toolchain/ToolchainVersion.h"

#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Command {

namespace {

/// Where the records lie, below the build output directory.
constexpr std::string_view RecordDirectory = "environment";

/**
 * The record named @p name, from the root of a project.
 */
std::filesystem::path recordPath(const std::string_view name)
{
    return std::filesystem::path{ Build::OutputDirectory } / RecordDirectory / (std::string{ name } + ".toml");
}

/**
 * Leave @p items recorded under @p name of @p project, and warn on standard
 * error of each change since, as @p render describes it, and of a record
 * that cannot be written.
 */
void noteRecord(const Project::LoadedProject& project,
                const std::string_view name,
                const std::vector<Environment::RecordedItem>& items,
                std::string (&render)(const Environment::EnvironmentChange&))
{
    const std::filesystem::path record = recordPath(name);
    const Environment::EnvironmentUpdate update = Environment::updateEnvironmentRecord(project.root / record, items);
    for (const Environment::EnvironmentChange& change : update.changes) {
        std::cerr << render(change);
    }
    if (update.writeError) {
        std::cerr << renderUnwrittenEnvironmentRecord(record, update.writeError);
    }
}

/**
 * Add @p value to @p items under @p name, when it can be told.
 */
void addIfKnown(std::vector<Environment::RecordedItem>& items, const std::string_view name, const std::optional<std::string>& value)
{
    if (value.has_value()) {
        items.push_back(Environment::RecordedItem{ .name = std::string{ name }, .value = *value });
    }
}

/**
 * The parts of the environment a build with @p settings runs in, as
 * noteBuildEnvironment() tells them.
 */
std::vector<Environment::RecordedItem> buildEnvironment(const RuntimeEnvironment& env, const Compile::BuildSettings& settings, const bool systemCompilers)
{
    std::vector<Environment::RecordedItem> items;
    addIfKnown(items, GlibcItem, Toolchain::hostGlibcVersion().transform([](const Toolchain::ToolchainVersion& version) {
        return version.text();
    }));
    const std::optional<Toolchain::HostEnvironment> host = Toolchain::hostEnvironment();
    const std::string_view platform = host.has_value() ? host->platform : std::string_view{};
    addIfKnown(items, MacSdkItem, Toolchain::sdkVersion(platform, env.sdkRoot, Toolchain::askXcrunForSdkPath));
    if (systemCompilers) {
        addIfKnown(items, SystemCxxCompilerItem, Toolchain::identityText(settings.cxx.driver.identity()));
        if (settings.c.has_value()) {
            addIfKnown(items, SystemCCompilerItem, Toolchain::identityText(settings.c->driver.identity()));
        }
    }
    return items;
}

/**
 * The version of @p tool, as an item to record.
 */
std::vector<Environment::RecordedItem> toolItems(const Tool::ExternalTool& tool)
{
    return { { .name = tool.name, .value = tool.version } };
}

/**
 * The name of the record of the builds for @p profile.
 */
std::string recordNameOf(const Compile::BuildProfile profile)
{
    return std::filesystem::path{ Compile::buildDirectoryOf(profile) }.filename().string();
}

}  // anonymous namespace

void noteBuildEnvironment(const RuntimeEnvironment& env,
                          const Project::LoadedProject& project,
                          const ProjectCompiles& compiles)
{
    noteRecord(project, recordNameOf(compiles.settings.profile), buildEnvironment(env, compiles.settings, compiles.systemCompilers), renderBuildEnvironmentChange);
}

void noteCmake(const Project::LoadedProject& project, const Compile::BuildProfile profile, const Tool::ExternalTool& cmake)
{
    noteRecord(project, recordNameOf(profile), { { .name = std::string{ CmakeItem }, .value = cmake.version } }, renderBuildEnvironmentChange);
}

void noteFormatTool(const Project::LoadedProject& project, const Tool::ExternalTool& tool)
{
    noteRecord(project, "format", toolItems(tool), renderFormatToolChange);
}

void noteCheckTool(const Project::LoadedProject& project, const Tool::ExternalTool& tool)
{
    noteRecord(project, "check", toolItems(tool), renderCheckToolChange);
}

}  // namespace scrap::Command
