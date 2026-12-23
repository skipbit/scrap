#include "cmake/CmakeBuild.h"

#include "cmake/ConfigureCommand.h"
#include "cmake/ToolchainFile.h"
#include "file/FileLock.h"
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

/// The file in the binary directory that holds what CMake wrote while it built
/// a copy, over every time it went on.
constexpr std::string_view BuildLogName = ".scrap-build-log";

/// The file that records the source the build in a directory is of.
constexpr std::string_view SourceRecord = ".scrap-source";

/// The file a build in a directory holds a lock on.
constexpr std::string_view LockName = ".scrap-lock";

/// Where FetchContent keeps what it fetches, in the binary directory.
constexpr std::string_view FetchedDirectory = "_deps";

/// What the name of the directory of fetched sources ends with.
constexpr std::string_view FetchedSourceSuffix = "-src";

/// Where fetched sources are while the build around them is removed.
constexpr std::string_view KeptDirectory = "kept";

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
                                           .ignoresWarningErrors = request.ignoresWarningErrors && canIgnoreWarningErrors(request.cmake.version),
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
 * Set aside the sources FetchContent fetched for an earlier build of the
 * source of @p request, when it is offline and cannot fetch them again.
 */
std::expected<void, BuildFailure> setFetchedAside(const BuildRequest& request)
{
    const std::filesystem::path kept = request.directory / KeptDirectory;
    const std::filesystem::path fetched = binaryDirectory(request.directory) / FetchedDirectory;
    std::error_code ec;
    std::filesystem::remove_all(kept, ec);
    const auto source = File::readWholeFile(request.directory / SourceRecord);
    if (! ec && request.offline && source.has_value() && (*source == request.source.root.string()) && std::filesystem::is_directory(fetched)) {
        std::filesystem::rename(fetched, kept, ec);
    }
    if (ec) {
        return std::unexpected(NotPrepared{ .path = kept, .reason = ec.message() });
    }
    return {};
}

/**
 * Put the sources that setFetchedAside() kept for @p request where
 * FetchContent looks for them. What is beside them belongs to the build that
 * was removed.
 */
std::expected<void, BuildFailure> putFetchedBack(const BuildRequest& request)
{
    const std::filesystem::path kept = request.directory / KeptDirectory;
    const std::filesystem::path fetched = binaryDirectory(request.directory) / FetchedDirectory;
    std::error_code ec;
    if (! std::filesystem::exists(kept, ec)) {
        return {};
    }
    std::filesystem::create_directories(fetched, ec);
    for (auto it = std::filesystem::directory_iterator{ kept, ec }; ! ec && (it != std::filesystem::directory_iterator{}); it.increment(ec)) {
        const std::filesystem::path name = it->path().filename();
        if (name.string().ends_with(FetchedSourceSuffix)) {
            std::filesystem::rename(it->path(), fetched / name, ec);
        }
        if (ec) {
            break;
        }
    }
    if (! ec) {
        std::filesystem::remove_all(kept, ec);
    }
    if (ec) {
        return std::unexpected(NotPrepared{ .path = fetched, .reason = ec.message() });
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
 * LANGUAGE has compilers write English, as gcc translates the word its
 * warnings are found by, also for files that can change.
 */
Process::EnvironmentChanges environmentFor(const BuildRequest& request)
{
    Process::EnvironmentChanges changes{ .withheld = Git::repositoryVariables(), .given = { "LANGUAGE=C" } };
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
 * its environment, and return what it wrote, also adding it to @p log if any.
 */
std::expected<std::string, BuildFailure> outputOf(const BuildRequest& request, const BuildPhase phase, const std::vector<std::string>& command, const std::vector<std::string>& given, const std::optional<std::filesystem::path>& log = std::nullopt)
{
    Process::EnvironmentChanges environment = environmentFor(request);
    environment.given.insert(environment.given.end(), given.begin(), given.end());
    auto completion = Process::runProgram(command,
                                          Process::RunOptions{ .workingDirectory = request.directory,
                                                               .capture = Process::OutputCapture::Combined,
                                                               .group = Process::ProcessGroup::Caller,
                                                               .timeout = std::nullopt,
                                                               .outputLimit = std::nullopt,
                                                               .environment = std::move(environment),
                                                               .log = log });
    if (! completion.has_value()) {
        return std::unexpected(CmakeFailed{ .phase = phase, .failure = Tool::ToolNotRun{ .code = completion.error() } });
    }
    if (completion->exitCode != 0) {
        return std::unexpected(CmakeFailed{ .phase = phase, .failure = Tool::ToolFailed{ .exitCode = completion->exitCode, .signal = completion->signal, .output = std::move(completion->output) } });
    }
    return std::move(completion->output);
}

/**
 * Run @p command as outputOf() does, without what it wrote.
 */
std::expected<void, BuildFailure> run(const BuildRequest& request, const BuildPhase phase, const std::vector<std::string>& command, const std::vector<std::string>& given = {})
{
    return outputOf(request, phase, command, given).transform([](const std::string&) {
    });
}

/**
 * Build @p request, which is configured, and return what CMake wrote. For a
 * copy that is all it wrote since it was configured from nothing: a build that
 * goes on compiles only the rest.
 */
std::expected<std::string, BuildFailure> build(const BuildRequest& request)
{
    const std::filesystem::path binary = binaryDirectory(request.directory);
    const std::vector<std::string> command{ request.cmake.program.string(), "--build", binary.string(), "--parallel", std::to_string(request.parallelism) };
    if (! request.source.copied.has_value()) {
        return outputOf(request, BuildPhase::Build, command, {});
    }
    const std::filesystem::path log = binary / BuildLogName;
    return outputOf(request, BuildPhase::Build, command, {}, log).transform([&](std::string output) {
        return File::readWholeFile(log).value_or(std::move(output));
    });
}

/**
 * Configure @p request from nothing, and record it as @p record.
 */
std::expected<void, BuildFailure> configure(const BuildRequest& request, const std::string& record)
{
    return setFetchedAside(request)
        .and_then([&] {
        return removeEarlierBuild(request);
    })
        .and_then([&] {
        return putFetchedBack(request);
    })
        .and_then([&] {
        return place(request.directory / SourceRecord, request.source.root.string());
    })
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
 * Whether @p request is not offline and the build there is was: CMake may
 * have gone on without what it could not fetch.
 */
bool returnsOnline(const BuildRequest& request)
{
    std::error_code ec;
    return ! request.offline && std::filesystem::exists(binaryDirectory(request.directory) / OfflineMark, ec);
}

/**
 * Configure @p request again, over the build there is, when it returns online,
 * and have a copy installed anew. A build that is offline is marked for that.
 */
std::expected<void, BuildFailure> followNetwork(const BuildRequest& request)
{
    const std::filesystem::path mark = binaryDirectory(request.directory) / OfflineMark;
    if (request.offline) {
        return place(mark, {});
    }
    if (! returnsOnline(request)) {
        return {};
    }
    std::error_code ec;
    if (request.source.copied.has_value()) {
        std::filesystem::remove_all(installDirectory(request.directory), ec);
    }
    if (ec) {
        return std::unexpected(NotPrepared{ .path = installDirectory(request.directory), .reason = ec.message() });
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
 * hold. On macOS it also runs ranlib on each static library it installs, which
 * writes the time into the library unless ZERO_AR_DATE is set.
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
    if (auto installed = run(request, BuildPhase::Install, command, { "DESTDIR=" + staging.string(), "ZERO_AR_DATE=1" }); ! installed.has_value()) {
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
    return ! returnsOnline(request) && finishedFor(installDirectory(request.directory), recordOf(request));
}

std::expected<std::optional<std::string>, BuildFailure> buildAndInstall(const BuildRequest& request)
{
    const std::filesystem::path lockFile = request.directory / LockName;
    std::error_code ec;
    std::filesystem::create_directories(request.directory, ec);
    const auto lock = File::FileLock::acquire(lockFile);
    if (! lock.has_value()) {
        return std::unexpected(NotPrepared{ .path = lockFile, .reason = lock.error().message() });
    }
    if (isInstalled(request)) {
        return std::nullopt;
    }
    const std::string record = recordOf(request);
    if (! finishedFor(binaryDirectory(request.directory), record)) {
        if (auto configured = configure(request, record); ! configured.has_value()) {
            return std::unexpected(std::move(configured.error()));
        }
    }
    std::string written;
    return followNetwork(request)
        .and_then([&] {
        return build(request);
    })
        .and_then([&](std::string output) {
        written = std::move(output);
        return install(request);
    })
        .and_then([&] {
        return recordInstalled(request, record);
    })
        .transform([&] {
        return std::optional{ std::move(written) };
    });
}

}  // namespace scrap::Cmake
