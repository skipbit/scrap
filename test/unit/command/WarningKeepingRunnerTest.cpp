#include "command/WarningKeepingRunner.h"

#include "build/BuildStep.h"
#include "build/StepRunner.h"
#include "command/DependencyWarnings.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

using scrap::Build::BuildStep;
using scrap::Build::StepFailure;
using scrap::Build::StepFailureKind;
using scrap::Build::StepKind;
using scrap::Build::StepResult;
using scrap::Build::StepRunner;
using scrap::Command::BuildWarnings;
using scrap::Command::keptWarnings;
using scrap::Command::WarningKeepingRunner;
using scrap::TestSupport::TempDirectory;

namespace {

/// Every step comes to the result it holds.
class FixedRunner final : public StepRunner {
public:
    StepResult result;

    StepResult run([[maybe_unused]] const BuildStep& step) override
    {
        return result;
    }
};

/**
 * The step that compiles @p source in @p directory, of the fetched
 * @p dependency if any.
 */
BuildStep compileStep(const std::filesystem::path& directory, const std::string& source, const std::optional<std::string>& dependency)
{
    return BuildStep{ .kind = StepKind::Compile,
                      .target = "mylib",
                      .subject = source,
                      .directory = directory,
                      .output = source + ".o",
                      .arguments = {},
                      .inputs = {},
                      .searchedDirectories = {},
                      .dependencyFile = std::nullopt,
                      .fetchedDependency = dependency };
}

StepResult wrote(const std::string& output)
{
    return StepResult{ .output = output, .failure = std::nullopt };
}

StepResult failedWith(const std::string& output)
{
    return StepResult{ .output = output, .failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = 1 } };
}

}  // namespace

/**
 * Those of a source an earlier build compiled count with those of this one,
 * and those of another dependency or of no step do not.
 */
TEST(WarningKeepingRunnerTest, KeepsTheWarningsOfEachSource)
{
    const TempDirectory temp;
    const BuildStep first = compileStep(temp.path(), "a.cpp", "mylib");
    const BuildStep second = compileStep(temp.path(), "b.cpp", "mylib");
    const BuildStep other = compileStep(temp.path(), "c.cpp", "other");
    FixedRunner programs;
    programs.result = wrote("a.cpp:1:1: warning: first\n");
    EXPECT_TRUE(WarningKeepingRunner{ programs }.run(first).output.empty());

    WarningKeepingRunner runner{ programs };
    programs.result = wrote("b.cpp:1:1: warning: second\n");
    EXPECT_TRUE(runner.run(second).output.empty());
    EXPECT_TRUE(runner.run(other).output.empty());

    EXPECT_EQ(runner.compiledDependencies(), (std::set<std::string>{ "mylib", "other" }));
    const BuildWarnings both = keptWarnings({ first, second, other }, "mylib");
    EXPECT_EQ(both.count, 2);
    EXPECT_EQ(both.text, "a.cpp:1:1: warning: first\nb.cpp:1:1: warning: second\n");
    EXPECT_EQ(keptWarnings({ second }, "mylib").count, 1);
}

/**
 * A source compiled again without a warning, or that failed, has none kept.
 */
TEST(WarningKeepingRunnerTest, ForgetsTheWarningsOfASourceCompiledAgain)
{
    const TempDirectory temp;
    const BuildStep step = compileStep(temp.path(), "a.cpp", "mylib");
    FixedRunner programs;
    WarningKeepingRunner runner{ programs };
    const std::string warned = "a.cpp:1:1: warning: w\n";
    for (const StepResult& after : { wrote("a.cpp:1:1: note: n\n"), failedWith(warned) }) {
        programs.result = wrote(warned);
        EXPECT_TRUE(runner.run(step).output.empty());
        ASSERT_EQ(keptWarnings({ step }, "mylib").count, 1);
        programs.result = after;

        EXPECT_EQ(runner.run(step).output, after.output);

        EXPECT_EQ(keptWarnings({ step }, "mylib").count, 0);
    }
}

TEST(WarningKeepingRunnerTest, LeavesTheOutputOfTheProjectAlone)
{
    const TempDirectory temp;
    const BuildStep step = compileStep(temp.path(), "a.cpp", std::nullopt);
    FixedRunner programs;
    programs.result = wrote("a.cpp:1:1: warning: w\n");
    WarningKeepingRunner runner{ programs };

    EXPECT_EQ(runner.run(step).output, "a.cpp:1:1: warning: w\n");

    EXPECT_TRUE(runner.compiledDependencies().empty());
    EXPECT_TRUE(std::filesystem::is_empty(temp.path()));
}

TEST(WarningKeepingRunnerTest, LeavesWarningsItCannotKeepInTheResult)
{
    const TempDirectory temp;
    FixedRunner programs;
    programs.result = wrote("a.cpp:1:1: warning: w\n");
    WarningKeepingRunner runner{ programs };

    EXPECT_EQ(runner.run(compileStep(temp.path() / "missing", "a.cpp", "mylib")).output, "a.cpp:1:1: warning: w\n");
}
