#include "command/ProjectDiagnostic.h"

#include "build/BuildLock.h"
#include "build/BuildOutput.h"
#include "build/BuildStep.h"
#include "command/FixErrorsHint.h"
#include "command/PermissionHint.h"
#include "command/PrintableText.h"
#include "command/ProjectArgument.h"
#include "command/WriteFailureHint.h"
#include "compile/CompilationDatabase.h"
#include "project/DirectoryWalk.h"
#include "project/FileKinds.h"
#include "project/LanguageStandard.h"
#include "project/ManifestError.h"
#include "project/ProjectCreator.h"
#include "project/ProjectLoader.h"
#include "project/ProjectLocator.h"
#include "project/SourceCollector.h"
#include "project/TargetResolver.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

static_assert(EchoedValueLimit == Project::MaxProjectNameLength, "a value cut for echo is longer than any project name");

/// Next step for a path argument that cannot be searched from.
constexpr std::string_view PathHint = "hint: pass a directory inside a project, or omit the path to use the current directory\n";

/// Next step for a path taken by something else.
constexpr std::string_view ExistingPathHint = "hint: check what is already at that path\n";

/// The library the linker of LLVM 17 to 22 cannot start without.
constexpr std::string_view LinkerLibxml2Library = "libxml2.so.2";

/// What the loader of the system writes when a program cannot start without it.
constexpr std::string_view LinkerLibxml2LoadFailure = "error while loading shared libraries: libxml2.so.2";
static_assert(LinkerLibxml2LoadFailure.ends_with(LinkerLibxml2Library));

/// Next step when the linker could not start without libxml2.
constexpr std::string_view LinkerLibxml2Hint = "hint: the linker of this toolchain needs libxml2.so.2; install libxml2 on this machine, or use a newer LLVM\n";
static_assert(LinkerLibxml2Hint.contains(LinkerLibxml2Library));

/// Next step when a signal stopped the compiler, which running out of memory does.
constexpr std::string_view CompilerMemoryHint = "hint: check that the compiler has enough memory and run the command again\n";

/// Next step when the compiler found earlier could not be started.
constexpr std::string_view CompilerRunHint = "hint: check that the compiler can be run, or set CXX to another one\n";

/// What to do when a signal stopped the archiver.
constexpr std::string_view ArchiverMemoryHint = "hint: check that the system has enough memory and run the command again\n";

/// What to do when the archiver could not be started.
constexpr std::string_view ArchiverRunHint = "hint: check that the archiver can be run, or set CXX to another compiler\n";

/**
 * The rule a new project name follows, as scrap::Project::isValidProjectName()
 * checks it.
 */
std::string projectNameHint()
{
    std::string text = "hint: use up to ";
    text += std::to_string(Project::MaxProjectNameLength);
    text += " letters, digits, '-' and '_', starting with a letter\n";
    return text;
}

std::string render(const Project::NotADirectory& error)
{
    std::string text = "error: '";
    text += printablePath(error.path);
    text += "' is not a directory\n";
    text += PathHint;
    return text;
}

std::string render(const Project::PathInaccessible& error)
{
    std::string text = "error: cannot access '";
    text += printablePath(error.path);
    text += "': ";
    text += error.reason;
    text += '\n';
    text += PermissionHint;
    return text;
}

std::string render(const Project::ProjectNotFound& error)
{
    std::string text = "error: could not find ";
    text += Project::ManifestFileName;
    text += " in '";
    text += printablePath(error.startDir);
    text += "' or any parent directory\n";
    text += "hint: run 'scrap new <project-name>' to create a project\n";
    return text;
}

/**
 * A manifest that could not be read points at the file itself; one whose
 * contents are wrong points at editing it. The project being built writes
 * the manifest, and the parser quotes what it read, so the line is shown as
 * text.
 */
std::string render(const Project::ManifestError& error)
{
    std::string text = printableText(Project::describe(error));
    if (error.kind == Project::ManifestErrorKind::Unreadable) {
        text += "\nhint: check that ";
        text += Project::ManifestFileName;
        text += " is a readable file\n";
    } else {
        text += "\nhint: correct ";
        text += Project::ManifestFileName;
        text += " and run the command again\n";
    }
    return text;
}

std::string render(const Project::InvalidProjectName& error)
{
    std::string text;
    if (error.name.empty()) {
        text = "error: the project name is empty\n";
    } else {
        text = "error: '";
        text += printableEcho(error.name);
        text += "' is not a valid project name\n";
    }
    text += projectNameHint();
    return text;
}

std::string render(const Project::PathExists& error)
{
    std::string text = "error: '";
    text += printablePath(error.path);
    text += "' already exists\n";
    text += "hint: choose another name, or run the command in another directory\n";
    return text;
}

/**
 * The next step for a directory or file that could not be created, chosen by
 * what the operating system reported.
 */
std::string_view cannotCreateHint(const std::error_code& code)
{
    if (const auto shared = sharedWriteHint(code)) {
        return *shared;
    }
    if (code == std::errc::read_only_file_system) {
        return "hint: run the command in a writable directory\n";
    }
    if (code == std::errc::invalid_argument) {
        return "hint: choose a template whose files stay inside the project\n";
    }
    if (code == std::errc::file_exists) {
        return ExistingPathHint;
    }
    return "hint: check that the directory exists and can be written\n";
}

/**
 * The next step for a build output that could not be written, chosen by what
 * the operating system reported. The output goes inside the project, so the
 * last resort points at the project directory.
 */
std::string_view cannotWriteBuildHint(const std::error_code& code)
{
    if (const auto shared = sharedWriteHint(code)) {
        return *shared;
    }
    if (code == std::errc::not_a_directory || code == std::errc::file_exists || code == std::errc::is_a_directory) {
        return ExistingPathHint;
    }
    return "hint: check that the project directory can be written\n";
}

/**
 * What the failed step was doing to its path, in the words the output uses.
 */
std::string_view describeStep(const Compile::DatabaseWriteStep step)
{
    switch (step) {
    case Compile::DatabaseWriteStep::CreateDirectory:
        return "create";
    case Compile::DatabaseWriteStep::WriteFile:
        return "write";
    }
    // Every step is answered above, so a step added without a word here fails
    // the build rather than being described as one of the others.
    std::unreachable();
}

std::string render(const Project::CannotCreate& error)
{
    std::string text = "error: cannot create '";
    text += printablePath(error.path);
    text += "': ";
    text += error.reason;
    text += '\n';
    if (error.leftBehind.has_value()) {
        text += "hint: remove the partly created '";
        text += printablePath(*error.leftBehind);
        text += "' before trying again\n";
    } else {
        text += cannotCreateHint(error.code);
    }
    return text;
}

std::string render(const Project::SourceScanFailure& failure)
{
    return renderSourceScanFailure(failure);
}

/**
 * A declared file that names a source under another path points at the
 * manifest, where the path is written.
 */
std::string render(const Project::SourceNamedTwice& error)
{
    std::string text = "error: ";
    text += Project::ManifestFileName;
    text += " names '";
    text += printablePath(error.declared);
    text += "', which is the same file as '";
    text += printablePath(error.found);
    text += "'\nhint: correct ";
    text += Project::ManifestFileName;
    text += " and run the command again\n";
    return text;
}

/// The items joined with ", ", the last one with " or ".
std::string joinWithOr(std::span<const std::string_view> items)
{
    std::string text;
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (index != 0) {
            text += (index + 1 == items.size()) ? " or " : ", ";
        }
        text += items[index];
    }
    return text;
}

/**
 * Render whichever alternative @p error holds.
 */
template <typename... Alternatives>
std::string renderAlternative(const std::variant<Alternatives...>& error)
{
    return std::visit([](const auto& alternative) -> std::string {
        return render(alternative);
    }, error);
}

}  // anonymous namespace

std::string renderProjectError(const Project::ProjectError& error)
{
    return renderAlternative(error);
}

std::string renderEmptyPathArgumentError()
{
    return "error: the path argument is empty\n";
}

std::string renderEmptyPathArgument()
{
    return renderEmptyPathArgumentError() + std::string{ PathHint };
}

std::string renderProjectArgumentError(const ProjectArgumentError& error)
{
    if (std::holds_alternative<EmptyPathArgument>(error)) {
        return renderEmptyPathArgument();
    }
    return renderProjectError(std::get<Project::ProjectError>(error));
}

std::string renderNoTargetToBuild(const std::filesystem::path& projectRoot)
{
    std::string text = "error: no target to build in '";
    text += printablePath(projectRoot);
    text += "'\nhint: add a [[bin]] or [[lib]] section to ";
    text += Project::ManifestFileName;
    text += ", or create ";
    text += Project::DefaultEntryPoint;
    text += '\n';
    return text;
}

std::string renderNoExecutableToRun(const std::filesystem::path& projectRoot)
{
    std::string text = "error: no executable to run in '";
    text += printablePath(projectRoot);
    text += "'\nhint: add a [[bin]] section to ";
    text += Project::ManifestFileName;
    text += ", or create ";
    text += Project::DefaultEntryPoint;
    text += '\n';
    return text;
}

namespace {

/**
 * The quoted project root, followed by the names of @p names as the manifest
 * states them, when there are any.
 */
std::string rootAndNames(const std::filesystem::path& projectRoot, const std::vector<std::string>& names)
{
    std::string text = "'";
    text += printablePath(projectRoot);
    text += "'";
    for (std::size_t index = 0; index < names.size(); ++index) {
        text += (index == 0) ? ": " : ", ";
        text += printableName(names[index]);
    }
    return text;
}

}  // anonymous namespace

std::string renderSeveralExecutablesToRun(const std::filesystem::path& projectRoot, const std::vector<std::string>& names)
{
    std::string text = "error: more than one executable to run in ";
    text += rootAndNames(projectRoot, names);
    text += "\nhint: pass --bin with one of them\n";
    return text;
}

std::string renderNoTargetNamed(const std::filesystem::path& projectRoot,
                                const std::string_view requested,
                                const std::vector<std::string>& names)
{
    std::string text = "error: no target named '";
    text += printableEcho(requested);
    text += "' in ";
    text += rootAndNames(projectRoot, names);
    if (names.empty()) {
        text += "\nhint: omit --target, since ";
        text += Project::ManifestFileName;
        text += " declares no targets\n";
        return text;
    }
    text += "\nhint: pass one of the targets listed, or omit --target to build them all\n";
    return text;
}

std::string renderNoExecutableNamed(const std::filesystem::path& projectRoot,
                                    const std::string_view requested,
                                    const std::vector<std::string>& names)
{
    std::string text = "error: no executable named '";
    text += printableEcho(requested);
    text += "' in ";
    text += rootAndNames(projectRoot, names);
    text += "\nhint: pass one of the executables listed\n";
    return text;
}

namespace {

/**
 * The next step for an executable that could not be started, chosen by what
 * the operating system reported.
 */
std::string_view cannotStartHint(const std::error_code& code)
{
    if (code == std::errc::permission_denied || code == std::errc::operation_not_permitted) {
        return PermissionHint;
    }
    if (code == std::errc::argument_list_too_long) {
        return "hint: pass fewer or shorter arguments after '--'\n";
    }
    return "hint: check that the executable can be run on this system\n";
}

}  // anonymous namespace

std::string renderExecutableNotStarted(const std::filesystem::path& executable, const std::error_code& code)
{
    std::string text = "error: cannot run '";
    text += printablePath(executable);
    text += "': ";
    text += code.message();
    text += '\n';
    text += cannotStartHint(code);
    return text;
}

std::string renderSourceScanFailure(const Project::SourceScanFailure& failure)
{
    std::string text = "error: cannot read '";
    text += printablePath(failure.directory);
    text += "': ";
    text += failure.reason;
    text += '\n';
    text += PermissionHint;
    return text;
}

std::string renderSourceCollectionError(const Project::SourceCollectionError& error)
{
    return renderAlternative(error);
}

std::string renderLeftOut(const Project::LeftOutEntry& entry)
{
    std::string text = "warning: leaving out '";
    text += printablePath(entry.path);
    text += "', ";
    switch (entry.reason) {
    case Project::LeftOutReason::ExtensionSpelling:
        text += "whose extension is not ";
        text += joinWithOr(Project::SourceExtensions);
        text += " in lower case";
        break;
    case Project::LeftOutReason::DirectoryLink:
        text += "a symbolic link to a directory outside src/, which scrap does not follow";
        break;
    case Project::LeftOutReason::BrokenLink:
        text += "a symbolic link to a file that does not exist";
        break;
    }
    text += '\n';
    return text;
}

std::string renderCompilationDatabaseFailure(const Compile::DatabaseWriteFailure& failure)
{
    std::string text = "error: cannot ";
    text += describeStep(failure.step);
    text += " '";
    text += printablePath(failure.path);
    text += "': ";
    text += failure.code.message();
    text += '\n';
    text += cannotWriteBuildHint(failure.code);
    return text;
}

namespace {

/**
 * The first line of a step that failed: which file the build stopped at, and
 * for a compilation, the target it was building.
 */
std::string describeFailedStep(const Build::BuildStep& step)
{
    switch (step.kind) {
    case Build::StepKind::Compile: {
        std::string text = "error: failed to compile '";
        text += printablePath((step.directory / step.subject).lexically_normal());
        text += "' for '";
        text += printableName(step.target);
        text += '\'';
        return text;
    }
    case Build::StepKind::Archive: {
        std::string text = "error: failed to archive '";
        text += printablePath((step.directory / step.output).lexically_normal());
        text += '\'';
        return text;
    }
    case Build::StepKind::Link: {
        std::string text = "error: failed to link '";
        text += printablePath((step.directory / step.output).lexically_normal());
        text += '\'';
        return text;
    }
    }
    // Every kind is answered above, so a kind added without a message here
    // fails the build rather than being reported as one of the others.
    std::unreachable();
}

/**
 * The program a step of @p kind runs, as the messages name it, with what to
 * do when it cannot be started or a signal stops it.
 */
struct StepTool {
    std::string_view name;        ///< "the compiler" or "the archiver".
    std::string_view runHint;     ///< Ends in a newline.
    std::string_view memoryHint;  ///< Ends in a newline.
};

StepTool toolFor(const Build::StepKind kind)
{
    switch (kind) {
    case Build::StepKind::Compile:
    case Build::StepKind::Link:
        return { .name = "the compiler", .runHint = CompilerRunHint, .memoryHint = CompilerMemoryHint };
    case Build::StepKind::Archive:
        return { .name = "the archiver", .runHint = ArchiverRunHint, .memoryHint = ArchiverMemoryHint };
    }
    // Every kind is answered above, so a kind added without a tool here
    // fails the build rather than being reported as the compiler.
    std::unreachable();
}

/**
 * The error line of a step that failed, and the hint that goes with it.
 */
struct StepFailureReport {
    std::string error;      ///< Ends in a newline.
    std::string_view hint;  ///< Ends in a newline.
};

/**
 * What to do about a step that exited with a failure: install libxml2 when
 * the loader could not start the linker without it, as it cannot start the
 * LLVM linker of 17 to 22, and fix the errors reported otherwise, including
 * those of a project that links with libxml2 itself.
 */
std::string_view exitHint(const Build::FailedStep& failed)
{
    if ((failed.step.kind == Build::StepKind::Link) && failed.output.contains(LinkerLibxml2LoadFailure)) {
        return LinkerLibxml2Hint;
    }
    return FixErrorsHint;
}

StepFailureReport reportStepFailure(const Build::FailedStep& failed)
{
    const StepTool tool = toolFor(failed.step.kind);
    switch (failed.failure.kind) {
    case Build::StepFailureKind::CannotCreateDirectory:
        return { .error = "error: cannot create '" + printablePath(failed.failure.path) + "': " + failed.failure.code.message() + '\n',
                 .hint = cannotWriteBuildHint(failed.failure.code) };
    case Build::StepFailureKind::CannotStart:
        return { .error = "error: cannot run '" + printablePath(failed.failure.path) + "': " + failed.failure.code.message() + '\n',
                 .hint = tool.runHint };
    case Build::StepFailureKind::Signalled:
        return { .error = describeFailedStep(failed.step) + ": " + std::string{ tool.name } + " was stopped by signal " + std::to_string(failed.failure.status) + '\n',
                 .hint = tool.memoryHint };
    case Build::StepFailureKind::Exited:
        return { .error = describeFailedStep(failed.step) + '\n', .hint = exitHint(failed) };
    }
    // Every kind is answered above, so a kind added without a message here
    // fails the build rather than being reported as one of the others.
    std::unreachable();
}

}  // anonymous namespace

std::string renderSdkNotFound(const std::filesystem::path& compiler)
{
    std::string text = "error: cannot find the macOS SDK for '";
    text += printablePath(compiler);
    text += "': 'xcrun --show-sdk-path' gave no path\n";
    text += "hint: install the Command Line Tools with 'xcode-select --install', or set SDKROOT to the SDK\n";
    return text;
}

std::string renderUnsupportedStandard(const std::filesystem::path& compiler, const Project::LanguageStandard standard)
{
    std::string text = "error: '";
    text += printablePath(compiler);
    text += "' does not support C++";
    text += Project::standardNumber(standard);
    text += "\nhint: use a newer compiler, or set std in ";
    text += Project::ManifestFileName;
    text += " to an older standard\n";
    return text;
}

std::string renderUnsupportedStandard(const std::filesystem::path& compiler, const Project::CStandard standard)
{
    std::string text = "error: '";
    text += printablePath(compiler);
    text += "' does not support C";
    text += Project::standardNumber(standard);
    text += "\nhint: use a newer compiler, or set c-std in ";
    text += Project::ManifestFileName;
    text += " to an older standard\n";
    return text;
}

std::string renderSeveralLibraries()
{
    return "error: only one [[lib]] is supported per project\n"
           "hint: build the other libraries as projects of their own\n";
}

std::string renderLibraryWithoutSources(const std::string_view name)
{
    std::string text = "error: the library '";
    text += printableName(name);
    text += "' has no sources\nhint: add sources under src/, or name one with src\n";
    return text;
}

/**
 * The archiver's name is written as a path, since the compiler may answer
 * with one.
 */
std::string renderArchiverNotFound(const std::string_view archiver, const std::filesystem::path& compiler)
{
    std::string text = "error: cannot find the archiver '";
    text += printablePath(std::filesystem::path{ archiver });
    text += "' that '";
    text += printablePath(compiler);
    text += "' uses\nhint: install it, or set CXX to another compiler\n";
    return text;
}

std::string renderArchiverNotNamed(const std::filesystem::path& compiler)
{
    std::string text = "error: cannot ask '";
    text += printablePath(compiler);
    text += "' which archiver it uses\nhint: set CXX to a compiler that answers -print-prog-name=ar\n";
    return text;
}

std::string renderStepFailures(const std::vector<Build::FailedStep>& failures)
{
    std::string text;
    std::vector<std::string_view> hints;
    for (const Build::FailedStep& failed : failures) {
        const StepFailureReport report = reportStepFailure(failed);
        text += report.error;
        if (std::ranges::find(hints, report.hint) == hints.end()) {
            hints.push_back(report.hint);
        }
    }
    for (const std::string_view hint : hints) {
        text += hint;
    }
    return text;
}

std::string renderBuildLockFailure(const Build::BuildLockFailure& failure)
{
    std::string text = (failure.step == Build::BuildLockStep::CreateDirectory) ? "error: cannot create '" : "error: cannot lock '";
    text += printablePath(failure.path);
    text += "': ";
    text += failure.code.message();
    text += '\n';
    text += cannotWriteBuildHint(failure.code);
    return text;
}

std::string renderOutputRemovalFailure(const Build::OutputRemovalFailure& failure)
{
    const std::string path = printablePath(failure.path);
    switch (failure.problem) {
    case Build::OutputRemovalProblem::CannotInspect:
        return "error: cannot access '" + path + "': " + failure.code.message() + '\n' + std::string{ PermissionHint };
    case Build::OutputRemovalProblem::NotADirectory:
        return "error: '" + path + "' is not a directory\n" + std::string{ ExistingPathHint };
    case Build::OutputRemovalProblem::CannotRemove:
        return "error: cannot remove '" + path + "': " + failure.code.message() + '\n' + std::string{ PermissionHint };
    }
    // Every problem is answered above, so a problem added without a message
    // here fails the build rather than being reported as one of the others.
    std::unreachable();
}

std::string renderCreateProjectError(const Project::CreateProjectError& error)
{
    return renderAlternative(error);
}

}  // namespace scrap::Command
