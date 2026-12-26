#include "command/ProjectDiagnostic.h"

#include "build/BuildOutput.h"
#include "build/BuildStep.h"
#include "compile/CompilationDatabase.h"
#include "project/LanguageStandard.h"
#include "project/ManifestError.h"
#include "project/ProjectLoader.h"
#include "project/SourceCollector.h"

#include <gtest/gtest.h>

#include <cerrno>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

using scrap::Build::BuildLockStep;
using scrap::Build::BuildStep;
using scrap::Build::FailedStep;
using scrap::Build::OutputRemovalFailure;
using scrap::Build::OutputRemovalProblem;
using scrap::Build::StepFailure;
using scrap::Build::StepFailureKind;
using scrap::Build::StepKind;
using scrap::Command::renderArchiverNotFound;
using scrap::Command::renderArchiverNotNamed;
using scrap::Command::renderBuildLockFailure;
using scrap::Command::renderCompilationDatabaseFailure;
using scrap::Command::renderExecutableNotStarted;
using scrap::Command::renderLeftOut;
using scrap::Command::renderLibraryWithoutSources;
using scrap::Command::renderNoExecutableNamed;
using scrap::Command::renderNoExecutableToRun;
using scrap::Command::renderNoTargetNamed;
using scrap::Command::renderNoTargetToBuild;
using scrap::Command::renderOutputRemovalFailure;
using scrap::Command::renderProjectError;
using scrap::Command::renderSdkNotFound;
using scrap::Command::renderSeveralExecutablesToRun;
using scrap::Command::renderSeveralLibraries;
using scrap::Command::renderSourceCollectionError;
using scrap::Command::renderSourceScanFailure;
using scrap::Command::renderStepFailures;
using scrap::Command::renderUnsupportedStandard;
using scrap::Compile::DatabaseWriteFailure;
using scrap::Compile::DatabaseWriteStep;
using scrap::Project::CStandard;
using scrap::Project::LanguageStandard;
using scrap::Project::LeftOutEntry;
using scrap::Project::LeftOutReason;
using scrap::Project::ManifestError;
using scrap::Project::ManifestErrorKind;
using scrap::Project::NotADirectory;
using scrap::Project::PathInaccessible;
using scrap::Project::ProjectError;
using scrap::Project::ProjectNotFound;
using scrap::Project::SourceNamedTwice;
using scrap::Project::SourcePosition;
using scrap::Project::SourceScanFailure;

/**
 * A start path that is not a directory is named, with how to pass one.
 */
TEST(ProjectDiagnosticTest, RendersAPathThatIsNotADirectory)
{
    const ProjectError error = NotADirectory{ .path = "/home/me/typo" };

    EXPECT_EQ(renderProjectError(error),
              "error: '/home/me/typo' is not a directory\n"
              "hint: pass a directory inside a project, or omit the path to use the current directory\n");
}

/**
 * A path that cannot be examined carries the system's reason.
 */
TEST(ProjectDiagnosticTest, RendersAPathThatCannotBeAccessed)
{
    const ProjectError error = PathInaccessible{ .path = "/root/proj", .reason = "Permission denied" };

    EXPECT_EQ(renderProjectError(error),
              "error: cannot access '/root/proj': Permission denied\n"
              "hint: check the permissions of the path\n");
}

/**
 * A missing project names the directory searched from, with how to make one.
 */
TEST(ProjectDiagnosticTest, RendersAMissingProject)
{
    const ProjectError error = ProjectNotFound{ .startDir = "/home/me/work" };

    EXPECT_EQ(renderProjectError(error),
              "error: could not find scrap.toml in '/home/me/work' or any parent directory\n"
              "hint: run 'scrap new <project-name>' to create a project\n");
}

/**
 * A path comes from the user or from the directory scrap runs in, and can
 * hold any byte, so what a terminal would act on in it is shown as text.
 */
TEST(ProjectDiagnosticTest, RendersAPathItCannotSearchFromAsText)
{
    const std::filesystem::path path = "/home/me/\x1b]0;t\x07";
    const std::string shown = "/home/me/\\x1B]0;t\\x07";

    EXPECT_EQ(renderProjectError(NotADirectory{ .path = path }),
              "error: '" + shown + "' is not a directory\n" + "hint: pass a directory inside a project, or omit the path to use the current directory\n");
    EXPECT_EQ(renderProjectError(PathInaccessible{ .path = path, .reason = "Permission denied" }),
              "error: cannot access '" + shown + "': Permission denied\n" + "hint: check the permissions of the path\n");
    EXPECT_EQ(renderProjectError(ProjectNotFound{ .startDir = path }),
              "error: could not find scrap.toml in '" + shown + "' or any parent directory\n" + "hint: run 'scrap new <project-name>' to create a project\n");
}

/**
 * A project with nothing to build names its root, and both ways to give it a
 * target: declaring one, or placing the file the default layout expects.
 */
TEST(ProjectDiagnosticTest, RendersAProjectWithNoTargetToBuild)
{
    EXPECT_EQ(renderNoTargetToBuild("/home/me/work/hello"),
              "error: no target to build in '/home/me/work/hello'\n"
              "hint: add a [[bin]] or [[lib]] section to scrap.toml, or create src/main.cpp\n");
}

/**
 * A source directory that cannot be read is named with the system's reason,
 * and points at the permissions.
 */
TEST(ProjectDiagnosticTest, RendersASourceDirectoryThatCannotBeRead)
{
    const SourceScanFailure failure{ .directory = "/home/me/hello/src/private", .reason = "Permission denied" };

    EXPECT_EQ(renderSourceScanFailure(failure),
              "error: cannot read '/home/me/hello/src/private': Permission denied\n"
              "hint: check the permissions of the path\n");
}

/**
 * The directory is a path the user named, so it reaches the terminal as text.
 */
TEST(ProjectDiagnosticTest, EscapesAControlCharacterInASourceDirectory)
{
    const SourceScanFailure failure{ .directory = "/home/me/hello/src/a\x1b[31m", .reason = "Permission denied" };

    EXPECT_EQ(renderSourceScanFailure(failure),
              "error: cannot read '/home/me/hello/src/a\\x1B[31m': Permission denied\n"
              "hint: check the permissions of the path\n");
}

/**
 * A declared file that names a source under another path is shown with both
 * paths, and points at the manifest.
 */
TEST(ProjectDiagnosticTest, RendersADeclaredFileThatNamesASourceTwice)
{
    const SourceNamedTwice error{ .declared = "src/Main.cpp", .found = "src/main.cpp" };

    EXPECT_EQ(renderSourceCollectionError(error),
              "error: scrap.toml names 'src/Main.cpp', which is the same file as 'src/main.cpp'\n"
              "hint: correct scrap.toml and run the command again\n");
}

/**
 * A source extension spelled in another case is named with the spellings
 * that are compiled.
 */
TEST(ProjectDiagnosticTest, RendersASourceExtensionSpelledInAnotherCaseLeftOut)
{
    const LeftOutEntry entry{ .path = "src/Helper.Cpp", .reason = LeftOutReason::ExtensionSpelling };

    EXPECT_EQ(renderLeftOut(entry), "warning: leaving out 'src/Helper.Cpp', whose extension is not .cpp, .cc, .cxx or .c in lower case\n");
}

/**
 * A link below src/ to a directory outside it is named as one scrap does not
 * follow.
 */
TEST(ProjectDiagnosticTest, RendersALinkToADirectoryLeftOut)
{
    const LeftOutEntry entry{ .path = "src/shared", .reason = LeftOutReason::DirectoryLink };

    EXPECT_EQ(renderLeftOut(entry), "warning: leaving out 'src/shared', a symbolic link to a directory outside src/, which scrap does not follow\n");
}

/**
 * A link named as a source that names no file is named as such.
 */
TEST(ProjectDiagnosticTest, RendersALinkToNothingLeftOut)
{
    const LeftOutEntry entry{ .path = "src/util.cpp", .reason = LeftOutReason::BrokenLink };

    EXPECT_EQ(renderLeftOut(entry), "warning: leaving out 'src/util.cpp', a symbolic link to a file that does not exist\n");
}

/**
 * A source directory that cannot be read reaches the same text through the
 * error of the whole collection.
 */
TEST(ProjectDiagnosticTest, RendersASourceScanFailureAmongTheCollectionErrors)
{
    const SourceScanFailure failure{ .directory = "/home/me/hello/src/private", .reason = "Permission denied" };

    EXPECT_EQ(renderSourceCollectionError(failure), renderSourceScanFailure(failure));
}

/**
 * A build directory that cannot be created is named with the system's reason.
 * The reason is the platform's wording, so it is read back from the code.
 */
TEST(ProjectDiagnosticTest, RendersABuildDirectoryThatCannotBeCreated)
{
    const auto code = std::make_error_code(std::errc::permission_denied);
    const DatabaseWriteFailure failure{ .step = DatabaseWriteStep::CreateDirectory, .path = "/home/me/hello/build/debug", .code = code };

    EXPECT_EQ(renderCompilationDatabaseFailure(failure),
              "error: cannot create '/home/me/hello/build/debug': " + code.message()
                  + "\n"
                    "hint: check the permissions of the path\n");
}

/**
 * A database that cannot be written is named with the system's reason, and a
 * full disk points at freeing space.
 */
TEST(ProjectDiagnosticTest, RendersADatabaseThatCannotBeWritten)
{
    const auto code = std::make_error_code(std::errc::no_space_on_device);
    const DatabaseWriteFailure failure{ .step = DatabaseWriteStep::WriteFile,
                                        .path = "/home/me/hello/build/debug/compile_commands.json",
                                        .code = code };

    EXPECT_EQ(renderCompilationDatabaseFailure(failure),
              "error: cannot write '/home/me/hello/build/debug/compile_commands.json': " + code.message()
                  + "\n"
                    "hint: free some disk space and run the command again\n");
}

/**
 * The hint follows what the system reported: something already in the way,
 * a used-up quota, and anything else, a read-only file system among them.
 */
TEST(ProjectDiagnosticTest, ChoosesTheHintForABuildOutputByTheReason)
{
    const auto hintFor = [](const std::error_code& code) {
        const std::string text = renderCompilationDatabaseFailure(
            DatabaseWriteFailure{ .step = DatabaseWriteStep::CreateDirectory, .path = "/p/build/debug", .code = code });
        return text.substr(text.find("\nhint: ") + 1);
    };

    EXPECT_EQ(hintFor(std::make_error_code(std::errc::not_a_directory)), "hint: check what is already at that path\n");
    EXPECT_EQ(hintFor(std::make_error_code(std::errc::file_exists)), "hint: check what is already at that path\n");
    EXPECT_EQ(hintFor(std::make_error_code(std::errc::is_a_directory)), "hint: check what is already at that path\n");
    EXPECT_EQ(hintFor(std::make_error_code(std::errc::operation_not_permitted)), "hint: check the permissions of the path\n");
    EXPECT_EQ(hintFor(std::make_error_code(std::errc::read_only_file_system)), "hint: check that the project directory can be written\n");
#ifdef EDQUOT
    EXPECT_EQ(hintFor(std::error_code(EDQUOT, std::generic_category())), "hint: free some disk space and run the command again\n");
#endif
}

/**
 * The path is one the user's project lives at, so it reaches the terminal as
 * text.
 */
TEST(ProjectDiagnosticTest, EscapesAControlCharacterInABuildOutputPath)
{
    const auto code = std::make_error_code(std::errc::permission_denied);
    const DatabaseWriteFailure failure{ .step = DatabaseWriteStep::CreateDirectory,
                                        .path = "/home/me/a\x1b[31m/build/debug",
                                        .code = code };

    EXPECT_EQ(renderCompilationDatabaseFailure(failure),
              "error: cannot create '/home/me/a\\x1B[31m/build/debug': " + code.message()
                  + "\n"
                    "hint: check the permissions of the path\n");
}

/**
 * A manifest error keeps its compiler-style location line.
 */
TEST(ProjectDiagnosticTest, RendersAManifestErrorWithItsLocation)
{
    const ProjectError error = ManifestError{ .file = "/home/me/app/scrap.toml",
                                              .position = SourcePosition{ .line = 1, .column = 1 },
                                              .key = "package.name",
                                              .message = "required key is missing",
                                              .kind = ManifestErrorKind::Invalid };

    EXPECT_EQ(renderProjectError(error),
              "/home/me/app/scrap.toml:1:1: error: package.name: required key is missing\n"
              "hint: correct scrap.toml and run the command again\n");
}

/**
 * The project being built writes its manifest, so its path, a key it names
 * and the parser's message, which quotes what it read, show what a terminal
 * would act on as text.
 */
TEST(ProjectDiagnosticTest, RendersAManifestErrorAsText)
{
    const ProjectError error = ManifestError{ .file = "/home/me/\x1b]0;t\x07/scrap.toml",
                                              .position = SourcePosition{ .line = 2, .column = 7 },
                                              .key = "package.k\x1b[2J",
                                              .message = "already the entry point of the executable 'x\xc2\x9by'",
                                              .kind = ManifestErrorKind::Invalid };

    EXPECT_EQ(renderProjectError(error),
              "/home/me/\\x1B]0;t\\x07/scrap.toml:2:7: error: package.k\\x1B[2J: "
              "already the entry point of the executable 'x\\xC2\\x9By'\n"
              "hint: correct scrap.toml and run the command again\n");
}

/**
 * A manifest that could not be read points at the file, not at its contents.
 */
TEST(ProjectDiagnosticTest, RendersAnUnreadableManifest)
{
    const ProjectError error = ManifestError{ .file = "/home/me/app/scrap.toml",
                                              .position = std::nullopt,
                                              .key = {},
                                              .message = "cannot open the manifest",
                                              .kind = ManifestErrorKind::Unreadable };

    EXPECT_EQ(renderProjectError(error),
              "/home/me/app/scrap.toml: error: cannot open the manifest\n"
              "hint: check that scrap.toml is a readable file\n");
}

/**
 * A manifest without a position is still judged by its kind: a missing
 * [package] table is a fault in the contents.
 */
TEST(ProjectDiagnosticTest, RendersAMissingTableAsAContentsError)
{
    const ProjectError error = ManifestError{ .file = "/home/me/app/scrap.toml",
                                              .position = std::nullopt,
                                              .key = "package",
                                              .message = "required table is missing",
                                              .kind = ManifestErrorKind::Invalid };

    EXPECT_EQ(renderProjectError(error),
              "/home/me/app/scrap.toml: error: package: required table is missing\n"
              "hint: correct scrap.toml and run the command again\n");
}

/**
 * An explicitly empty path argument is named as such, with the path hint.
 */
TEST(ProjectDiagnosticTest, RendersAnEmptyPathArgument)
{
    EXPECT_EQ(scrap::Command::renderEmptyPathArgument(),
              "error: the path argument is empty\n"
              "hint: pass a directory inside a project, or omit the path to use the current directory\n");
}

/**
 * A project argument error that holds an empty path argument renders the
 * same text renderEmptyPathArgument() does.
 */
TEST(ProjectDiagnosticTest, RendersAProjectArgumentErrorHoldingAnEmptyPath)
{
    const scrap::Command::ProjectArgumentError error = scrap::Command::EmptyPathArgument{};

    EXPECT_EQ(scrap::Command::renderProjectArgumentError(error),
              "error: the path argument is empty\n"
              "hint: pass a directory inside a project, or omit the path to use the current directory\n");
}

/**
 * A project argument error that holds a project error renders the same text
 * renderProjectError() does.
 */
TEST(ProjectDiagnosticTest, RendersAProjectArgumentErrorHoldingAProjectError)
{
    const scrap::Command::ProjectArgumentError error = ProjectNotFound{ .startDir = "/home/me" };

    EXPECT_EQ(scrap::Command::renderProjectArgumentError(error),
              "error: could not find scrap.toml in '/home/me' or any parent directory\n"
              "hint: run 'scrap new <project-name>' to create a project\n");
}

/**
 * An empty project name is named as such, with the naming rule.
 */
TEST(ProjectDiagnosticTest, RendersAnEmptyProjectName)
{
    const scrap::Project::CreateProjectError error = scrap::Project::InvalidProjectName{ .name = "" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: the project name is empty\n"
              "hint: use up to 64 letters, digits, '-' and '_', starting with a letter\n");
}

/**
 * An invalid project name is quoted, with the naming rule.
 */
TEST(ProjectDiagnosticTest, RendersAnInvalidProjectName)
{
    const scrap::Project::CreateProjectError error = scrap::Project::InvalidProjectName{ .name = "a/b" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: 'a/b' is not a valid project name\n"
              "hint: use up to 64 letters, digits, '-' and '_', starting with a letter\n");
}

/**
 * Bytes a terminal would act on are shown as \xNN instead of being written raw.
 */
TEST(ProjectDiagnosticTest, EscapesControlCharactersInAProjectName)
{
    const scrap::Project::CreateProjectError error = scrap::Project::InvalidProjectName{ .name = "a\nb\x1b[2J" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: 'a\\x0Ab\\x1B[2J' is not a valid project name\n"
              "hint: use up to 64 letters, digits, '-' and '_', starting with a letter\n");
}

/**
 * Bytes outside ASCII are shown as \xNN as well.
 */
TEST(ProjectDiagnosticTest, EscapesNonAsciiBytesInAProjectName)
{
    const scrap::Project::CreateProjectError error = scrap::Project::InvalidProjectName{ .name = "caf\xc3\xa9" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: 'caf\\xC3\\xA9' is not a valid project name\n"
              "hint: use up to 64 letters, digits, '-' and '_', starting with a letter\n");
}

/**
 * A backslash in a name is escaped too, so the escape marks an escaped byte
 * alone.
 */
TEST(ProjectDiagnosticTest, EscapesABackslashInAProjectName)
{
    const scrap::Project::CreateProjectError error = scrap::Project::InvalidProjectName{ .name = "a\\x0Ab" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: 'a\\x5Cx0Ab' is not a valid project name\n"
              "hint: use up to 64 letters, digits, '-' and '_', starting with a letter\n");
}

/**
 * A control character in a path is escaped, wherever the path came from.
 */
TEST(ProjectDiagnosticTest, EscapesControlCharactersInAPath)
{
    const scrap::Project::CreateProjectError error = scrap::Project::PathExists{ .path = "/home/me/w\nork/hello" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: '/home/me/w\\x0Aork/hello' already exists\n"
              "hint: choose another name, or run the command in another directory\n");
}

/**
 * The two bytes of a C1 control character are escaped together.
 */
TEST(ProjectDiagnosticTest, EscapesAC1ControlCharacterInAPath)
{
    const scrap::Project::CreateProjectError error = scrap::Project::PathExists{ .path = "/home/me/a\xc2\x9b"
                                                                                         "b/hello" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: '/home/me/a\\xC2\\x9Bb/hello' already exists\n"
              "hint: choose another name, or run the command in another directory\n");
}

/**
 * A byte in the C1 range on its own is escaped, since a terminal in an
 * eight-bit locale acts on it as a control character.
 */
TEST(ProjectDiagnosticTest, EscapesALoneByteInTheC1Range)
{
    const scrap::Project::CreateProjectError error = scrap::Project::PathExists{ .path = "/home/me/a\x9b"
                                                                                         "b/hello" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: '/home/me/a\\x9Bb/hello' already exists\n"
              "hint: choose another name, or run the command in another directory\n");
}

/**
 * A name longer than a project name may be is cut where it stops mattering.
 */
TEST(ProjectDiagnosticTest, CutsALongNameInTheMessage)
{
    const std::string name(scrap::Project::MaxProjectNameLength + 20, 'a');
    const scrap::Project::CreateProjectError error = scrap::Project::InvalidProjectName{ .name = name };

    const std::string message = scrap::Command::renderCreateProjectError(error);

    EXPECT_NE(message.find("error: '" + std::string(scrap::Project::MaxProjectNameLength, 'a') + "...' is not a valid"), std::string::npos)
        << message;
}

/**
 * Letters outside ASCII stay as they are, so a path keeps its own language.
 */
TEST(ProjectDiagnosticTest, KeepsLettersOutsideAsciiInAPath)
{
    const scrap::Project::CreateProjectError error = scrap::Project::PathExists{ .path = "/home/me/\xe4\xbd\x9c\xe6\xa5\xad/hello" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: '/home/me/\xe4\xbd\x9c\xe6\xa5\xad/hello' already exists\n"
              "hint: choose another name, or run the command in another directory\n");
}

/**
 * A quota that is used up points at freeing space, as a full disk does.
 */
TEST(ProjectDiagnosticTest, RendersAnExceededQuotaWithTheDiskSpaceHint)
{
#ifdef EDQUOT
    const scrap::Project::CreateProjectError error = scrap::Project::CannotCreate{ .path = "/home/me/work/hello/src/main.cpp",
                                                                                   .reason = "Disk quota exceeded",
                                                                                   .code = std::error_code(EDQUOT, std::generic_category()),
                                                                                   .leftBehind = std::nullopt };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: cannot create '/home/me/work/hello/src/main.cpp': Disk quota exceeded\n"
              "hint: free some disk space and run the command again\n");
#else
    GTEST_SKIP() << "EDQUOT is not defined on this system";
#endif
}

/**
 * An existing path is named, with a next step that keeps it intact.
 */
TEST(ProjectDiagnosticTest, RendersAnExistingPath)
{
    const scrap::Project::CreateProjectError error = scrap::Project::PathExists{ .path = "/home/me/work/hello" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: '/home/me/work/hello' already exists\n"
              "hint: choose another name, or run the command in another directory\n");
}

/**
 * A path refused for lack of permission carries the system's reason and points
 * at the permissions.
 */
TEST(ProjectDiagnosticTest, RendersAPathThatCannotBeCreated)
{
    const scrap::Project::CreateProjectError error
        = scrap::Project::CannotCreate{ .path = "/home/me/work/hello",
                                        .reason = "Permission denied",
                                        .code = std::make_error_code(std::errc::permission_denied),
                                        .leftBehind = std::nullopt };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: cannot create '/home/me/work/hello': Permission denied\n"
              "hint: check the permissions of the path\n");
}

/**
 * A full disk points at freeing space.
 */
TEST(ProjectDiagnosticTest, RendersAFullDiskWithItsOwnHint)
{
    const scrap::Project::CreateProjectError error
        = scrap::Project::CannotCreate{ .path = "/home/me/work/hello",
                                        .reason = "No space left on device",
                                        .code = std::make_error_code(std::errc::no_space_on_device),
                                        .leftBehind = std::nullopt };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: cannot create '/home/me/work/hello': No space left on device\n"
              "hint: free some disk space and run the command again\n");
}

/**
 * A read-only file system points at a writable directory.
 */
TEST(ProjectDiagnosticTest, RendersAReadOnlyFileSystemWithItsOwnHint)
{
    const scrap::Project::CreateProjectError error
        = scrap::Project::CannotCreate{ .path = "/mnt/cdrom/hello",
                                        .reason = "Read-only file system",
                                        .code = std::make_error_code(std::errc::read_only_file_system),
                                        .leftBehind = std::nullopt };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: cannot create '/mnt/cdrom/hello': Read-only file system\n"
              "hint: run the command in a writable directory\n");
}

/**
 * A partly created project that could not be removed is named in the hint, so
 * the next attempt does not stop at a directory the user did not make.
 */
TEST(ProjectDiagnosticTest, RendersAPartlyCreatedProjectLeftBehind)
{
    const scrap::Project::CreateProjectError error
        = scrap::Project::CannotCreate{ .path = "/home/me/work/hello/src/main.cpp",
                                        .reason = "No space left on device",
                                        .code = std::make_error_code(std::errc::no_space_on_device),
                                        .leftBehind = "/home/me/work/hello" };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: cannot create '/home/me/work/hello/src/main.cpp': No space left on device\n"
              "hint: remove the partly created '/home/me/work/hello' before trying again\n");
}

/**
 * A file already at the path, which creating it exclusively reports, points at
 * what is there rather than at the directory.
 */
TEST(ProjectDiagnosticTest, RendersAFileAlreadyAtThePath)
{
    const scrap::Project::CreateProjectError error = scrap::Project::CannotCreate{ .path = "/home/me/work/hello/src/main.cpp",
                                                                                   .reason = "File exists",
                                                                                   .code = std::make_error_code(std::errc::file_exists),
                                                                                   .leftBehind = std::nullopt };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: cannot create '/home/me/work/hello/src/main.cpp': File exists\n"
              "hint: check what is already at that path\n");
}

/**
 * A template file that leaves the project points at the template.
 */
TEST(ProjectDiagnosticTest, RendersATemplateFileOutsideTheProject)
{
    const scrap::Project::CreateProjectError error
        = scrap::Project::CannotCreate{ .path = "/home/me/work/hello/../outside.txt",
                                        .reason = "the template file path leaves the project directory",
                                        .code = std::make_error_code(std::errc::invalid_argument),
                                        .leftBehind = std::nullopt };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(error),
              "error: cannot create '/home/me/work/hello/../outside.txt': the template file path leaves the project "
              "directory\n"
              "hint: choose a template whose files stay inside the project\n");
}

/**
 * Any other failure, including one with no code, gets the general hint.
 */
TEST(ProjectDiagnosticTest, RendersAnyOtherFailureWithTheGeneralHint)
{
    const scrap::Project::CreateProjectError missing
        = scrap::Project::CannotCreate{ .path = "/home/me/gone/hello",
                                        .reason = "No such file or directory",
                                        .code = std::make_error_code(std::errc::no_such_file_or_directory),
                                        .leftBehind = std::nullopt };
    const scrap::Project::CreateProjectError uncoded = scrap::Project::CannotCreate{
        .path = "/home/me/work/hello/scrap.toml", .reason = "the file could not be written", .code = {}, .leftBehind = std::nullopt
    };

    EXPECT_EQ(scrap::Command::renderCreateProjectError(missing),
              "error: cannot create '/home/me/gone/hello': No such file or directory\n"
              "hint: check that the directory exists and can be written\n");
    EXPECT_EQ(scrap::Command::renderCreateProjectError(uncoded),
              "error: cannot create '/home/me/work/hello/scrap.toml': the file could not be written\n"
              "hint: check that the directory exists and can be written\n");
}

namespace {

/**
 * A step that compiles @p source for the target "hello".
 */
BuildStep compileStep(const char* source)
{
    return BuildStep{ .kind = StepKind::Compile,
                      .target = "hello",
                      .subject = source,
                      .directory = "/home/me/hello",
                      .output = "build/debug/obj/hello/src/main.cpp.o",
                      .arguments = { "/usr/bin/c++" },
                      .inputs = {},
                      .searchedDirectories = {},
                      .dependencyFile = std::nullopt,
                      .fetchedDependency = std::nullopt };
}

/**
 * A step that archives the library of the target "core".
 */
BuildStep archiveStep()
{
    return BuildStep{ .kind = StepKind::Archive,
                      .target = "core",
                      .subject = "build/debug/lib/libcore.a",
                      .directory = "/home/me/hello",
                      .output = "build/debug/lib/libcore.a",
                      .arguments = { "/usr/bin/ar" },
                      .inputs = {},
                      .searchedDirectories = {},
                      .dependencyFile = std::nullopt,
                      .fetchedDependency = std::nullopt };
}

/**
 * A step that links the executable of the target "hello".
 */
BuildStep linkStep()
{
    return BuildStep{ .kind = StepKind::Link,
                      .target = "hello",
                      .subject = "build/debug/bin/hello",
                      .directory = "/home/me/hello",
                      .output = "build/debug/bin/hello",
                      .arguments = { "/usr/bin/c++" },
                      .inputs = {},
                      .searchedDirectories = {},
                      .dependencyFile = std::nullopt,
                      .fetchedDependency = std::nullopt };
}

}  // namespace

/**
 * A compilation that failed names the source and the target it was building,
 * by the absolute path; the compiler has already said what is wrong.
 */
TEST(ProjectDiagnosticTest, RendersASourceThatFailedToCompile)
{
    const FailedStep failed{ .step = compileStep("src/main.cpp"),
                             .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 },
                             .output = "" };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: failed to compile '/home/me/hello/src/main.cpp' for 'hello'\n"
              "hint: fix the errors reported above and run the command again\n");
}

/**
 * A source written as ./<path>, so the compiler reads it as a file, is
 * reported by the path it names.
 */
TEST(ProjectDiagnosticTest, RendersASourceThatLooksLikeAnOption)
{
    const FailedStep failed{ .step = compileStep("./-x.cpp"),
                             .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 },
                             .output = "" };

    EXPECT_NE(renderStepFailures({ failed }).find("'/home/me/hello/-x.cpp'"), std::string::npos);
}

/**
 * A link that failed names the executable it was writing.
 */
TEST(ProjectDiagnosticTest, RendersAnExecutableThatFailedToLink)
{
    const FailedStep failed{ .step = linkStep(),
                             .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 },
                             .output = "" };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: failed to link '/home/me/hello/build/debug/bin/hello'\n"
              "hint: fix the errors reported above and run the command again\n");
}

/**
 * A link that failed because the linker could not start without libxml2,
 * as the LLVM linker of 17 to 22 cannot, asks for libxml2 rather than for
 * a fix to the code.
 */
TEST(ProjectDiagnosticTest, RendersALinkerThatNeedsLibxml2)
{
    const std::string output = "/t/bin/ld.lld: error while loading shared libraries: libxml2.so.2: cannot open shared object file: No such file or directory\n"
                               "clang++: error: unable to execute command: No such file or directory\n"
                               "clang++: error: linker command failed due to signal (use -v to see invocation)\n";
    const FailedStep failed{ .step = linkStep(),
                             .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 },
                             .output = output };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: failed to link '/home/me/hello/build/debug/bin/hello'\n"
              "hint: the linker of this toolchain needs libxml2.so.2; install libxml2 on this machine, or use a newer LLVM\n");
}

/**
 * A link of a project that uses libxml2 itself, and fails for its own
 * reason, asks for a fix to the code: only the loader failing to start the
 * linker asks for libxml2.
 */
TEST(ProjectDiagnosticTest, AsksForAFixWhenTheProjectsOwnLinkNamesLibxml2)
{
    const std::string output = "/usr/bin/ld: main.o: in function `main':\n"
                               "main.cpp:(.text+0x5): undefined reference to `xmlParseFile'\n"
                               "/usr/bin/ld: warning: libxml2.so.2, needed by libbar.so, not found (try using -rpath or -rpath-link)\n";
    const FailedStep failed{ .step = linkStep(),
                             .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 },
                             .output = output };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: failed to link '/home/me/hello/build/debug/bin/hello'\n"
              "hint: fix the errors reported above and run the command again\n");
}

/**
 * A compilation whose output names libxml2.so.2, as a source that includes
 * a header of it may, still asks for a fix to the code.
 */
TEST(ProjectDiagnosticTest, AsksForAFixWhenACompilationNamesLibxml2)
{
    const FailedStep failed{ .step = compileStep("src/main.cpp"),
                             .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 },
                             .output = "src/main.cpp:1:10: fatal error: libxml2.so.2: No such file or directory\n" };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: failed to compile '/home/me/hello/src/main.cpp' for 'hello'\n"
              "hint: fix the errors reported above and run the command again\n");
}

/**
 * An archive that failed names the library it was writing.
 */
TEST(ProjectDiagnosticTest, RendersALibraryThatFailedToArchive)
{
    const FailedStep failed{ .step = archiveStep(),
                             .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 },
                             .output = "" };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: failed to archive '/home/me/hello/build/debug/lib/libcore.a'\n"
              "hint: fix the errors reported above and run the command again\n");
}

/**
 * An archiver a signal stopped is named as the archiver, not the compiler.
 */
TEST(ProjectDiagnosticTest, RendersAnArchiverASignalStopped)
{
    const FailedStep failed{ .step = archiveStep(),
                             .failure = StepFailure{ .kind = StepFailureKind::Signalled, .path = {}, .code = {}, .status = 9 },
                             .output = "" };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: failed to archive '/home/me/hello/build/debug/lib/libcore.a': "
              "the archiver was stopped by signal 9\n"
              "hint: check that the system has enough memory and run the command again\n");
}

/**
 * An archiver that could not be started is named with the system's reason,
 * and a compiler with another archiver is what to turn to.
 */
TEST(ProjectDiagnosticTest, RendersAnArchiverThatCouldNotStart)
{
    const FailedStep failed{ .step = archiveStep(),
                             .failure = StepFailure{ .kind = StepFailureKind::CannotStart,
                                                     .path = "/usr/bin/ar",
                                                     .code = std::make_error_code(std::errc::permission_denied),
                                                     .status = 0 },
                             .output = "" };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: cannot run '/usr/bin/ar': " + std::make_error_code(std::errc::permission_denied).message()
                  + "\nhint: check that the archiver can be run, or set CXX to another compiler\n");
}

/**
 * A compiler a signal stopped wrote no diagnostic of its own, so the signal
 * is named along with a step to take.
 */
TEST(ProjectDiagnosticTest, RendersACompilerASignalStopped)
{
    const FailedStep failed{ .step = compileStep("src/main.cpp"),
                             .failure = StepFailure{ .kind = StepFailureKind::Signalled, .path = {}, .code = {}, .status = 9 },
                             .output = "" };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: failed to compile '/home/me/hello/src/main.cpp' for 'hello': "
              "the compiler was stopped by signal 9\n"
              "hint: check that the compiler has enough memory and run the command again\n");
}

/**
 * A compiler that could not be started is named with the system's reason.
 */
TEST(ProjectDiagnosticTest, RendersACompilerThatCouldNotStart)
{
    const FailedStep failed{ .step = compileStep("src/main.cpp"),
                             .failure = StepFailure{ .kind = StepFailureKind::CannotStart,
                                                     .path = "/usr/bin/c++",
                                                     .code = std::make_error_code(std::errc::permission_denied),
                                                     .status = 0 },
                             .output = "" };

    EXPECT_EQ(renderStepFailures({ failed }),
              "error: cannot run '/usr/bin/c++': " + std::make_error_code(std::errc::permission_denied).message()
                  + "\nhint: check that the compiler can be run, or set CXX to another one\n");
}

/**
 * A directory the build could not create is reported like any other path it
 * writes, with the hint the reason calls for.
 */
TEST(ProjectDiagnosticTest, RendersADirectoryAStepCouldNotCreate)
{
    const FailedStep failed{ .step = compileStep("src/main.cpp"),
                             .failure = StepFailure{ .kind = StepFailureKind::CannotCreateDirectory,
                                                     .path = "/home/me/hello/build/debug/obj",
                                                     .code = std::make_error_code(std::errc::not_a_directory),
                                                     .status = 0 },
                             .output = "" };

    const std::string text = renderStepFailures({ failed });

    EXPECT_NE(text.find("error: cannot create '/home/me/hello/build/debug/obj': "), std::string::npos) << text;
    EXPECT_NE(text.find("\nhint: check what is already at that path\n"), std::string::npos) << text;
}

/**
 * Each step that failed has its error line, in the order given, and a hint
 * they share is written once, after them.
 */
TEST(ProjectDiagnosticTest, RendersEveryStepThatFailedWithTheHintOnce)
{
    const StepFailure exited{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 };

    EXPECT_EQ(renderStepFailures({ FailedStep{ .step = compileStep("src/b.cpp"), .failure = exited, .output = "" },
                                   FailedStep{ .step = compileStep("src/a.cpp"), .failure = exited, .output = "" } }),
              "error: failed to compile '/home/me/hello/src/b.cpp' for 'hello'\n"
              "error: failed to compile '/home/me/hello/src/a.cpp' for 'hello'\n"
              "hint: fix the errors reported above and run the command again\n");
}

/**
 * Steps that failed in different ways are followed by each of their hints,
 * once and in the order they first appear; an error line is kept even when
 * another says the same.
 */
TEST(ProjectDiagnosticTest, RendersEachDifferentHintOnceInOrder)
{
    const StepFailure exited{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 };
    const StepFailure signalled{ .kind = StepFailureKind::Signalled, .path = {}, .code = {}, .status = 9 };

    EXPECT_EQ(renderStepFailures({ FailedStep{ .step = compileStep("src/a.cpp"), .failure = signalled, .output = "" },
                                   FailedStep{ .step = compileStep("src/b.cpp"), .failure = exited, .output = "" },
                                   FailedStep{ .step = compileStep("src/b.cpp"), .failure = exited, .output = "" },
                                   FailedStep{ .step = compileStep("src/c.cpp"), .failure = signalled, .output = "" } }),
              "error: failed to compile '/home/me/hello/src/a.cpp' for 'hello': the compiler was stopped by signal 9\n"
              "error: failed to compile '/home/me/hello/src/b.cpp' for 'hello'\n"
              "error: failed to compile '/home/me/hello/src/b.cpp' for 'hello'\n"
              "error: failed to compile '/home/me/hello/src/c.cpp' for 'hello': the compiler was stopped by signal 9\n"
              "hint: check that the compiler has enough memory and run the command again\n"
              "hint: fix the errors reported above and run the command again\n");
}

/**
 * A standard the compiler has no version of is reported before anything is
 * compiled, with the two ways out of it.
 */
TEST(ProjectDiagnosticTest, RendersAStandardTheCompilerCannotBuild)
{
    EXPECT_EQ(renderUnsupportedStandard("/usr/bin/g++", LanguageStandard::Cxx26),
              "error: '/usr/bin/g++' does not support C++26\n"
              "hint: use a newer compiler, or set std in scrap.toml to an older standard\n");
}

/**
 * A C standard the C compiler cannot build names that compiler and points at
 * c-std, not std.
 */
TEST(ProjectDiagnosticTest, RendersACStandardTheCCompilerCannotBuild)
{
    EXPECT_EQ(renderUnsupportedStandard("/usr/bin/gcc", CStandard::C23),
              "error: '/usr/bin/gcc' does not support C23\n"
              "hint: use a newer compiler, or set c-std in scrap.toml to an older standard\n");
}

TEST(ProjectDiagnosticTest, RendersAnSdkThatCannotBeFound)
{
    EXPECT_EQ(renderSdkNotFound("/Users/me/.scrap/toolchains/llvm/22.1.8/darwin-aarch64/bin/clang++"),
              "error: cannot find the macOS SDK for '/Users/me/.scrap/toolchains/llvm/22.1.8/darwin-aarch64/bin/clang++': 'xcrun --show-sdk-path' gave no path\n"
              "hint: install the Command Line Tools with 'xcode-select --install', or set SDKROOT to the SDK\n");
}

/**
 * A second library is reported without naming either, since the fix is to
 * move the others out, whichever they are.
 */
TEST(ProjectDiagnosticTest, RendersSeveralLibraries)
{
    EXPECT_EQ(renderSeveralLibraries(),
              "error: only one [[lib]] is supported per project\n"
              "hint: build the other libraries as projects of their own\n");
}

/**
 * A library with nothing to build it from is named as the manifest states
 * it.
 */
TEST(ProjectDiagnosticTest, RendersALibraryWithoutSources)
{
    EXPECT_EQ(renderLibraryWithoutSources("core"),
              "error: the library 'core' has no sources\n"
              "hint: add sources under src/, or name one with src\n");
}

/**
 * An archiver that cannot be found is named as the compiler named it, with
 * the compiler that named it.
 */
TEST(ProjectDiagnosticTest, RendersAnArchiverItCannotFind)
{
    EXPECT_EQ(renderArchiverNotFound("llvm-ar", "/usr/bin/clang++"),
              "error: cannot find the archiver 'llvm-ar' that '/usr/bin/clang++' uses\n"
              "hint: install it, or set CXX to another compiler\n");
}

/**
 * A compiler that cannot say which archiver it uses is named, with what it
 * was asked.
 */
TEST(ProjectDiagnosticTest, RendersACompilerThatCannotNameItsArchiver)
{
    EXPECT_EQ(renderArchiverNotNamed("/opt/cc/bin/c++"),
              "error: cannot ask '/opt/cc/bin/c++' which archiver it uses\n"
              "hint: set CXX to a compiler that answers -print-prog-name=ar\n");
}

/**
 * A build directory that cannot be locked is named by what failed.
 */
TEST(ProjectDiagnosticTest, RendersABuildDirectoryThatCannotBeLocked)
{
    const auto code = std::make_error_code(std::errc::permission_denied);

    EXPECT_EQ(renderBuildLockFailure({ .step = BuildLockStep::CreateDirectory, .path = "/home/me/hello/build/debug", .code = code }),
              "error: cannot create '/home/me/hello/build/debug': " + code.message()
                  + "\n"
                    "hint: check the permissions of the path\n");
    EXPECT_EQ(renderBuildLockFailure({ .step = BuildLockStep::LockFile, .path = "/home/me/hello/build/debug/.scrap-lock", .code = code }),
              "error: cannot lock '/home/me/hello/build/debug/.scrap-lock': " + code.message()
                  + "\n"
                    "hint: check the permissions of the path\n");
}

/**
 * Build output that cannot be examined is named with the system's reason.
 */
TEST(ProjectDiagnosticTest, RendersBuildOutputThatCannotBeExamined)
{
    const auto code = std::make_error_code(std::errc::permission_denied);
    const OutputRemovalFailure failure{ .problem = OutputRemovalProblem::CannotInspect, .path = "/home/me/hello/build", .code = code };

    EXPECT_EQ(renderOutputRemovalFailure(failure),
              "error: cannot access '/home/me/hello/build': " + code.message()
                  + "\n"
                    "hint: check the permissions of the path\n");
}

/**
 * A file where the build output belongs is named, and left to the user.
 */
TEST(ProjectDiagnosticTest, RendersAFileWhereTheBuildOutputBelongs)
{
    const OutputRemovalFailure failure{ .problem = OutputRemovalProblem::NotADirectory, .path = "/home/me/hello/build", .code = {} };

    EXPECT_EQ(renderOutputRemovalFailure(failure),
              "error: '/home/me/hello/build' is not a directory\n"
              "hint: check what is already at that path\n");
}

/**
 * Build output that cannot be removed is named with the system's reason.
 */
TEST(ProjectDiagnosticTest, RendersBuildOutputThatCannotBeRemoved)
{
    const auto code = std::make_error_code(std::errc::permission_denied);
    const OutputRemovalFailure failure{ .problem = OutputRemovalProblem::CannotRemove, .path = "/home/me/hello/build", .code = code };

    EXPECT_EQ(renderOutputRemovalFailure(failure),
              "error: cannot remove '/home/me/hello/build': " + code.message()
                  + "\n"
                    "hint: check the permissions of the path\n");
}

/**
 * A project with no executable is named, with where one comes from.
 */
TEST(ProjectDiagnosticTest, RendersAProjectWithNoExecutableToRun)
{
    EXPECT_EQ(renderNoExecutableToRun("/home/me/work/hello"),
              "error: no executable to run in '/home/me/work/hello'\n"
              "hint: add a [[bin]] section to scrap.toml, or create src/main.cpp\n");
}

/**
 * A project with more than one executable names them in the order given.
 */
TEST(ProjectDiagnosticTest, RendersAProjectWithMoreThanOneExecutableToRun)
{
    EXPECT_EQ(renderSeveralExecutablesToRun("/home/me/work/hello", { "app", "tool", "bench" }),
              "error: more than one executable to run in '/home/me/work/hello': app, tool, bench\n"
              "hint: pass --bin with one of them\n");
}

/**
 * A target asked for by a name the project lacks is named as typed, with the
 * targets there are to choose from.
 */
TEST(ProjectDiagnosticTest, RendersATargetNameTheProjectLacks)
{
    EXPECT_EQ(renderNoTargetNamed("/home/me/work/hello", "tol", { "app", "tool" }),
              "error: no target named 'tol' in '/home/me/work/hello': app, tool\n"
              "hint: pass one of the targets listed, or omit --target to build them all\n");
}

/**
 * A project that declares no targets has none to list, so the hint is to
 * leave out --target.
 */
TEST(ProjectDiagnosticTest, RendersATargetNameInAProjectWithNoTargets)
{
    EXPECT_EQ(renderNoTargetNamed("/home/me/work/hello", "app", {}),
              "error: no target named 'app' in '/home/me/work/hello'\n"
              "hint: omit --target, since scrap.toml declares no targets\n");
}

/**
 * The name comes from the command line, so a long one is cut as other values
 * from outside are, and a control character reaches the terminal as text.
 */
TEST(ProjectDiagnosticTest, ShortensAndEscapesATargetNameFromTheCommandLine)
{
    const std::string longName(70, 'x');

    EXPECT_EQ(renderNoTargetNamed("/p", longName, { "app" }),
              "error: no target named '" + std::string(64, 'x') + "...' in '/p': app\n"
                                                                  "hint: pass one of the targets listed, or omit --target to build them all\n");
    EXPECT_EQ(renderNoTargetNamed("/p", "a\x1b[31m", { "app" }),
              "error: no target named 'a\\x1B[31m' in '/p': app\n"
              "hint: pass one of the targets listed, or omit --target to build them all\n");
}

/**
 * An executable asked for by a name the project lacks lists the executables,
 * which leaves out a library of the name asked for.
 */
TEST(ProjectDiagnosticTest, RendersAnExecutableNameTheProjectLacks)
{
    EXPECT_EQ(renderNoExecutableNamed("/home/me/work/hello", "mylib", { "app", "tool" }),
              "error: no executable named 'mylib' in '/home/me/work/hello': app, tool\n"
              "hint: pass one of the executables listed\n");
}

/**
 * An executable that cannot be started is named with the system's reason,
 * and one it has no permission to start points at the permissions.
 */
TEST(ProjectDiagnosticTest, RendersAnExecutableThatCannotBeStarted)
{
    const auto code = std::make_error_code(std::errc::permission_denied);

    EXPECT_EQ(renderExecutableNotStarted("/home/me/work/hello/build/debug/bin/hello", code),
              "error: cannot run '/home/me/work/hello/build/debug/bin/hello': " + code.message()
                  + "\n"
                    "hint: check the permissions of the path\n");
}

/**
 * An executable that cannot be started for its arguments points at them.
 */
TEST(ProjectDiagnosticTest, RendersAnExecutableStartedWithTooLongArguments)
{
    const auto code = std::make_error_code(std::errc::argument_list_too_long);

    EXPECT_EQ(renderExecutableNotStarted("/home/me/work/hello/build/debug/bin/hello", code),
              "error: cannot run '/home/me/work/hello/build/debug/bin/hello': " + code.message()
                  + "\n"
                    "hint: pass fewer or shorter arguments after '--'\n");
}

/**
 * An executable that cannot be started for any other reason points at
 * whether it runs on this system at all.
 */
TEST(ProjectDiagnosticTest, RendersAnExecutableThisSystemCannotRun)
{
    const auto code = std::make_error_code(std::errc::executable_format_error);

    EXPECT_EQ(renderExecutableNotStarted("/home/me/work/hello/build/debug/bin/hello", code),
              "error: cannot run '/home/me/work/hello/build/debug/bin/hello': " + code.message()
                  + "\n"
                    "hint: check that the executable can be run on this system\n");
}
