#include "command/ProjectEnvironment.h"

#include "build/BuildOutput.h"
#include "command/EnvironmentItems.h"
#include "command/EnvironmentText.h"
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
 * The record named @p name of @p project.
 */
std::filesystem::path recordFile(const Project::LoadedProject& project, const std::string_view name)
{
    return project.root / Build::OutputDirectory / RecordDirectory / (std::string{ name } + ".toml");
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
 * The version of the macOS SDK a build compiles against: the one SDKROOT
 * names, or else the one xcrun names, as a compiler finds it.
 */
std::optional<std::string> macSdkVersion(const RuntimeEnvironment& env)
{
    const std::optional<std::filesystem::path> sdk = env.sdkRoot.empty() ? Toolchain::askXcrunForSdkPath() : std::filesystem::path{ env.sdkRoot };
    return sdk.and_then(Toolchain::sdkVersionAt);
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
    if (host.has_value() && (host->platform == "darwin")) {
        addIfKnown(items, MacSdkItem, macSdkVersion(env));
    }
    if (systemCompilers) {
        addIfKnown(items, SystemCxxCompilerItem, Toolchain::identityText(settings.cxx.driver.identity()));
        if (settings.c.has_value()) {
            addIfKnown(items, SystemCCompilerItem, Toolchain::identityText(settings.c->driver.identity()));
        }
    }
    return items;
}

/**
 * Record the version of @p tool under @p name of @p project, and return
 * what changed since.
 */
std::vector<Environment::EnvironmentChange> updateToolRecord(const Project::LoadedProject& project, const std::string_view name, const Tool::ExternalTool& tool)
{
    const std::vector<Environment::RecordedItem> items{ { .name = tool.name, .value = tool.version } };
    return Environment::updateEnvironmentRecord(recordFile(project, name), items);
}

}  // anonymous namespace

void noteBuildEnvironment(const RuntimeEnvironment& env,
                          const Project::LoadedProject& project,
                          const Compile::BuildProfile profile,
                          const Compile::BuildSettings& settings,
                          const bool systemCompilers)
{
    const std::string name = std::filesystem::path{ Compile::buildDirectoryOf(profile) }.filename().string();
    for (const Environment::EnvironmentChange& change : Environment::updateEnvironmentRecord(recordFile(project, name), buildEnvironment(env, settings, systemCompilers))) {
        std::cerr << renderBuildEnvironmentChange(change);
    }
}

void noteFormatTool(const Project::LoadedProject& project, const Tool::ExternalTool& tool)
{
    for (const Environment::EnvironmentChange& change : updateToolRecord(project, "format", tool)) {
        std::cerr << renderFormatToolChange(change);
    }
}

void noteCheckTool(const Project::LoadedProject& project, const Tool::ExternalTool& tool)
{
    for (const Environment::EnvironmentChange& change : updateToolRecord(project, "check", tool)) {
        std::cerr << renderCheckToolChange(change);
    }
}

}  // namespace scrap::Command
