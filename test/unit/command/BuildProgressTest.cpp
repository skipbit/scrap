#include "command/BuildProgress.h"

#include "build/BuildStep.h"
#include "command/DependencyWarnings.h"
#include "compile/BuildProfile.h"

#include <gtest/gtest.h>

#include <optional>
#include <sstream>
#include <string>

using scrap::Build::BuildStep;
using scrap::Build::StepFailure;
using scrap::Build::StepFailureKind;
using scrap::Build::StepKind;
using scrap::Build::StepResult;
using scrap::Command::DependencyWarnings;
using scrap::Command::renderBuildFinished;
using scrap::Command::renderRunning;
using scrap::Command::StreamBuildReporter;
using scrap::Compile::BuildProfile;

namespace {

BuildStep compileStep()
{
    return BuildStep{ .kind = StepKind::Compile,
                      .target = "hello",
                      .subject = "src/main.cpp",
                      .directory = "/home/me/hello",
                      .output = "build/debug/obj/hello/src/main.cpp.o",
                      .arguments = {},
                      .inputs = {},
                      .searchedDirectories = {},
                      .dependencyFile = std::nullopt,
                      .fetchedDependency = std::nullopt };
}

BuildStep archiveStep()
{
    return BuildStep{ .kind = StepKind::Archive,
                      .target = "core",
                      .subject = "build/debug/lib/libcore.a",
                      .directory = "/home/me/hello",
                      .output = "build/debug/lib/libcore.a",
                      .arguments = {},
                      .inputs = {},
                      .searchedDirectories = {},
                      .dependencyFile = std::nullopt,
                      .fetchedDependency = std::nullopt };
}

BuildStep linkStep()
{
    return BuildStep{ .kind = StepKind::Link,
                      .target = "hello",
                      .subject = "build/debug/bin/hello",
                      .directory = "/home/me/hello",
                      .output = "build/debug/bin/hello",
                      .arguments = {},
                      .inputs = {},
                      .searchedDirectories = {},
                      .dependencyFile = std::nullopt,
                      .fetchedDependency = std::nullopt };
}

/**
 * What a step that succeeded and wrote @p output came to.
 */
StepResult wrote(const std::string& output)
{
    return StepResult{ .output = output, .failure = std::nullopt };
}

}  // namespace

/**
 * A step says what it is doing, to what, in lines that line up.
 */
TEST(BuildProgressTest, WritesALineForEachStep)
{
    std::ostringstream out;
    DependencyWarnings warnings;
    StreamBuildReporter reporter{ out, false, warnings };

    reporter.started(compileStep());
    reporter.started(archiveStep());
    reporter.started(linkStep());

    EXPECT_EQ(out.str(),
              "   Compiling hello (src/main.cpp)\n"
              "   Archiving core (build/debug/lib/libcore.a)\n"
              "     Linking hello (build/debug/bin/hello)\n");
}

/**
 * What the compiler wrote follows the step it belongs to, and ends in a
 * newline whether or not the compiler wrote one.
 */
TEST(BuildProgressTest, WritesWhatTheProgramWrote)
{
    std::ostringstream out;
    DependencyWarnings warnings;
    StreamBuildReporter reporter{ out, false, warnings };

    reporter.finished(compileStep(), wrote("src/main.cpp:1:1: warning: unused"));

    EXPECT_EQ(out.str(), "src/main.cpp:1:1: warning: unused\n");
}

/**
 * A step that wrote nothing adds nothing.
 */
TEST(BuildProgressTest, WritesNothingForAProgramThatWroteNothing)
{
    std::ostringstream out;
    DependencyWarnings warnings;
    StreamBuildReporter reporter{ out, false, warnings };

    reporter.finished(compileStep(), wrote(""));

    EXPECT_TRUE(out.str().empty());
}

/**
 * Colour is left in where the output is a terminal, and taken out where it
 * is not.
 */
TEST(BuildProgressTest, KeepsColorOnlyWhereItWasAskedFor)
{
    const std::string colored = "\x1b[01;31m\x1b[Kerror\x1b[m\x1b[K: boom\n";
    std::ostringstream kept;
    std::ostringstream removed;

    DependencyWarnings warnings;
    StreamBuildReporter{ kept, true, warnings }.finished(compileStep(), wrote(colored));
    StreamBuildReporter{ removed, false, warnings }.finished(compileStep(), wrote(colored));

    EXPECT_EQ(kept.str(), colored);
    EXPECT_EQ(removed.str(), "error: boom\n");
}

/**
 * The warnings of a fetched dependency are kept apart. What else its
 * compiler wrote, and all it wrote of a source that failed, is written.
 */
TEST(BuildProgressTest, KeepsTheWarningsOfAFetchedDependencyApart)
{
    std::ostringstream out;
    DependencyWarnings warnings;
    StreamBuildReporter reporter{ out, false, warnings };
    BuildStep step = compileStep();
    step.fetchedDependency = "mylib";

    reporter.finished(step, wrote("a.cpp:1:1: warning: kept\n"));
    reporter.finished(step, wrote("something else\n"));
    reporter.finished(step, StepResult{ .output = "a.cpp:1:1: warning: w\na.cpp:2:1: error: e\n", .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 } });

    EXPECT_EQ(out.str(), "something else\na.cpp:1:1: warning: w\na.cpp:2:1: error: e\n");
    ASSERT_EQ(warnings.size(), 1);
    EXPECT_EQ(warnings.at("mylib").count, 1);
    EXPECT_EQ(warnings.at("mylib").text, "a.cpp:1:1: warning: kept\n");
}

/**
 * A name or a path the terminal would read as instructions is escaped, as
 * every other message escapes them.
 */
TEST(BuildProgressTest, EscapesWhatItCannotPrint)
{
    std::ostringstream out;
    DependencyWarnings warnings;
    StreamBuildReporter reporter{ out, false, warnings };
    BuildStep step = compileStep();
    step.target = "he\x1b[31mllo";

    reporter.started(step);

    EXPECT_EQ(out.str(), "   Compiling he\\x1B[31mllo (src/main.cpp)\n");
}

/**
 * A build that reached the end says so, and for which profile, in the same
 * lined-up form.
 */
TEST(BuildProgressTest, SaysWhenTheBuildIsDone)
{
    EXPECT_EQ(renderBuildFinished(BuildProfile::Debug), "    Finished debug build\n");
    EXPECT_EQ(renderBuildFinished(BuildProfile::Release), "    Finished release build\n");
}

/**
 * The executable about to be started is named in the same lined-up form.
 */
TEST(BuildProgressTest, SaysWhichExecutableIsStarted)
{
    EXPECT_EQ(renderRunning("hello", "build/debug/bin/hello"), "     Running hello (build/debug/bin/hello)\n");
}
