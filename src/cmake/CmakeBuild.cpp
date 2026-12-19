#include "cmake/CmakeBuild.h"

#include "cmake/ConfigureCommand.h"
#include "cmake/ToolchainFile.h"
#include "file/MirrorTree.h"
#include "file/WholeFile.h"
#include "git/RepositoryVariables.h"
#include "process/Subprocess.h"
#include "tool/ExternalTool.h"

#include <chrono>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Cmake {

namespace {

/// The file below the directory of a build that names its tools to CMake.
constexpr std::string_view ToolchainFileName = "toolchain.cmake";

/// The directory a source that must not be written to is copied to.
constexpr std::string_view CopyDirectory = "source";

/// The directory files that can change are installed to first.
constexpr std::string_view StagingDirectory = "staging";

/// The file, in the directory CMake builds in and in the one it installs to,
/// that records the request each was finished for.
constexpr std::string_view RecordName = ".scrap-request";

/// The file in the binary directory of a build that has been offline.
constexpr std::string_view OfflineMark = ".scrap-offline";

/// The file whose presence has CMake write what each target builds.
constexpr std::string_view CodeModelQuery = ".cmake/api/v1/query/codemodel-v2";

/**
 * Where CMake reads the project of @p request.
 */
std::filesystem::path sourceDirectory(const BuildRequest& request)
{
    if (! request.source.copied.has_value()) {
        return request.source.root;
    }
    return (request.directory / CopyDirectory / request.source.root.lexically_relative(*request.source.copied)).lexically_normal();
}

/**
 * The command that configures @p request.
 */
std::vector<std::string> configureCommandOf(const BuildRequest& request)
{
    return configureCommand(request.cmake.program,
                            Configuration{ .source = sourceDirectory(request),
                                           .binary = binaryDirectory(request.directory),
                                           .toolchainFile = request.directory / ToolchainFileName,
                                           .prefix = installDirectory(request.directory),
                                           .generator = request.generator,
                                           .buildType = request.buildType,
                                           .arguments = request.arguments });
}

/**
 * The line of a record that tells whether the program at @p path is the one
 * it was, as an upgrade puts another at the same path.
 */
std::string programLine(const std::filesystem::path& path)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    const auto written = std::chrono::duration_cast<std::chrono::nanoseconds>(std::filesystem::last_write_time(path, ec).time_since_epoch()).count();
    return "program " + path.string() + ' ' + std::to_string(size) + ' ' + std::to_string(written) + '\n';
}

/**
 * All that decides what @p request builds, but for the files of its source.
 */
std::string recordOf(const BuildRequest& request)
{
    std::string record = "cmake " + request.cmake.version + '\n';
    record += "source " + request.source.root.string() + '\n';
    for (const std::string& argument : configureCommandOf(request)) {
        record += "argument " + argument + '\n';
    }
    for (const std::filesystem::path& program : { request.tools.cCompiler, request.tools.cxxCompiler, request.tools.archiver }) {
        record += programLine(program);
    }
    record += renderToolchainFile(request.tools);
    return record;
}

/**
 * Whether what is in @p directory was finished for the request of @p record.
 */
bool finishedFor(const std::filesystem::path& directory, const std::string& record)
{
    const auto found = File::readWholeFile(directory / RecordName);
    return found.has_value() && (*found == record);
}

/**
 * Put @p content at @p path, in a directory made for it when there is none.
 */
std::expected<void, BuildFailure> place(const std::filesystem::path& path, const std::string_view content)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (! ec) {
        ec = File::replaceFile(path, content);
    }
    if (ec) {
        return std::unexpected(NotPrepared{ .path = path, .reason = ec.message() });
    }
    return {};
}

/**
 * Remove what an earlier build left of @p request, its records first.
 */
std::expected<void, BuildFailure> removeEarlierBuild(const BuildRequest& request)
{
    const std::filesystem::path binary = binaryDirectory(request.directory);
    const std::filesystem::path installed = installDirectory(request.directory);
    for (const std::filesystem::path& path : { installed / RecordName, binary / RecordName, installed, binary, request.directory / CopyDirectory, request.directory / StagingDirectory }) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        if (ec) {
            return std::unexpected(NotPrepared{ .path = path, .reason = ec.message() });
        }
    }
    return {};
}

/**
 * Copy the source of @p request when it must not be written to.
 */
std::expected<void, BuildFailure> copySource(const BuildRequest& request)
{
    if (! request.source.copied.has_value()) {
        return {};
    }
    const std::filesystem::path copy = request.directory / CopyDirectory;
    std::error_code ec;
    std::filesystem::copy(*request.source.copied, copy, std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks, ec);
    if (ec) {
        return std::unexpected(NotPrepared{ .path = copy, .reason = ec.message() });
    }
    return {};
}

/**
 * How the environment of CMake differs from that of scrap for @p request.
 */
Process::EnvironmentChanges environmentFor(const BuildRequest& request)
{
    Process::EnvironmentChanges changes{ .withheld = Git::repositoryVariables(), .given = {} };
    changes.withheld.insert(changes.withheld.end(), { "CFLAGS", "CXXFLAGS", "LDFLAGS", "DESTDIR", std::string{ OfflineVariable } });
    if (request.offline) {
        changes.given.push_back(std::string{ OfflineVariable } + "=1");
    }
    if (request.source.copied.has_value()) {
        changes.given.push_back("GIT_CEILING_DIRECTORIES=" + request.directory.string());
    }
    return changes;
}

/**
 * Run @p command, the @p phase of building @p request, with @p given set in
 * its environment.
 */
std::expected<void, BuildFailure> run(const BuildRequest& request, const BuildPhase phase, const std::vector<std::string>& command, const std::vector<std::string>& given = {})
{
    Process::EnvironmentChanges environment = environmentFor(request);
    environment.given.insert(environment.given.end(), given.begin(), given.end());
    auto completion = Process::runProgram(command,
                                          Process::RunOptions{ .workingDirectory = request.directory,
                                                               .capture = Process::OutputCapture::Combined,
                                                               .group = Process::ProcessGroup::Caller,
                                                               .timeout = std::nullopt,
                                                               .outputLimit = std::nullopt,
                                                               .environment = std::move(environment) });
    if (! completion.has_value()) {
        return std::unexpected(CmakeFailed{ .phase = phase, .failure = Tool::ToolNotRun{ .code = completion.error() } });
    }
    if (completion->exitCode != 0) {
        return std::unexpected(CmakeFailed{ .phase = phase, .failure = Tool::ToolFailed{ .exitCode = completion->exitCode, .signal = completion->signal, .output = std::move(completion->output) } });
    }
    return {};
}

/**
 * Configure @p request from nothing, and record it as @p record.
 */
std::expected<void, BuildFailure> configure(const BuildRequest& request, const std::string& record)
{
    return removeEarlierBuild(request)
        .and_then([&] {
        return place(request.directory / ToolchainFileName, renderToolchainFile(request.tools));
    })
        .and_then([&] {
        return place(binaryDirectory(request.directory) / CodeModelQuery, {});
    })
        .and_then([&] {
        return copySource(request);
    })
        .and_then([&] {
        return run(request, BuildPhase::Configure, configureCommandOf(request));
    })
        .and_then([&] {
        return place(binaryDirectory(request.directory) / RecordName, record);
    });
}

/**
 * Configure @p request again, over the build there is, when an earlier one was
 * offline and this one is not: CMake may have gone on without what it could
 * not fetch. A build that is offline is marked for that.
 */
std::expected<void, BuildFailure> followNetwork(const BuildRequest& request)
{
    const std::filesystem::path mark = binaryDirectory(request.directory) / OfflineMark;
    if (request.offline) {
        return place(mark, {});
    }
    std::error_code ec;
    if (! std::filesystem::exists(mark, ec)) {
        return {};
    }
    return run(request, BuildPhase::Configure, configureCommandOf(request)).and_then([&]() -> std::expected<void, BuildFailure> {
        std::filesystem::remove(mark, ec);
        if (ec) {
            return std::unexpected(NotPrepared{ .path = mark, .reason = ec.message() });
        }
        return {};
    });
}

/**
 * Install the build of @p request.
 *
 * CMake leaves an installed file whose time is within a second of the new
 * one, so files that can change are installed apart and compared by what they
 * hold.
 */
std::expected<void, BuildFailure> install(const BuildRequest& request)
{
    const std::vector<std::string> command{ request.cmake.program.string(), "--install", binaryDirectory(request.directory).string() };
    if (request.source.copied.has_value()) {
        return run(request, BuildPhase::Install, command);
    }
    const std::filesystem::path staging = request.directory / StagingDirectory;
    std::error_code ec;
    std::filesystem::remove_all(staging, ec);
    if (ec) {
        return std::unexpected(NotPrepared{ .path = staging, .reason = ec.message() });
    }
    if (auto installed = run(request, BuildPhase::Install, command, { "DESTDIR=" + staging.string() }); ! installed.has_value()) {
        return installed;
    }
    const std::filesystem::path prefix = installDirectory(request.directory);
    if (const std::error_code mirrored = File::mirrorTree(staging / prefix.relative_path(), prefix); mirrored) {
        return std::unexpected(NotPrepared{ .path = prefix, .reason = mirrored.message() });
    }
    return {};
}

/**
 * Record that the copy of @p request was installed, as @p record. Files that
 * can change are never taken to be installed, so nothing is recorded.
 */
std::expected<void, BuildFailure> recordInstalled(const BuildRequest& request, const std::string& record)
{
    if (! request.source.copied.has_value()) {
        return {};
    }
    return place(installDirectory(request.directory) / RecordName, record);
}

}  // anonymous namespace

std::optional<Generator> findGenerator(const std::vector<std::filesystem::path>& searchPaths)
{
    if (auto ninja = Tool::findTool("ninja", searchPaths); ninja.has_value()) {
        return Generator{ .name = "Ninja", .program = std::move(*ninja) };
    }
    if (auto make = Tool::findTool("make", searchPaths); make.has_value()) {
        return Generator{ .name = "Unix Makefiles", .program = std::move(*make) };
    }
    return std::nullopt;
}

std::filesystem::path binaryDirectory(const std::filesystem::path& directory)
{
    return directory / "cmake";
}

std::filesystem::path installDirectory(const std::filesystem::path& directory)
{
    return directory / "install";
}

bool isInstalled(const BuildRequest& request)
{
    return finishedFor(installDirectory(request.directory), recordOf(request));
}

std::expected<void, BuildFailure> buildAndInstall(const BuildRequest& request)
{
    if (isInstalled(request)) {
        return {};
    }
    const std::string record = recordOf(request);
    if (! finishedFor(binaryDirectory(request.directory), record)) {
        if (auto configured = configure(request, record); ! configured.has_value()) {
            return configured;
        }
    }
    const std::string cmake = request.cmake.program.string();
    const std::string binary = binaryDirectory(request.directory).string();
    return followNetwork(request)
        .and_then([&] {
        return run(request, BuildPhase::Build, { cmake, "--build", binary, "--parallel", std::to_string(request.parallelism) });
    })
        .and_then([&] {
        return install(request);
    })
        .and_then([&] {
        return recordInstalled(request, record);
    });
}

}  // namespace scrap::Cmake
