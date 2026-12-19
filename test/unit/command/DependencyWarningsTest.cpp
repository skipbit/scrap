#include "command/DependencyWarnings.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <sstream>
#include <string>
#include <system_error>

using scrap::Command::BuildWarnings;
using scrap::Command::holdsWarnings;
using scrap::Command::keepWarnings;
using scrap::Command::renderDependencyWarnings;
using scrap::Command::reportWarnings;
using scrap::Command::takeWarnings;
using scrap::TestSupport::TempDirectory;

TEST(DependencyWarningsTest, TakesWhatHoldsAWarningWithoutItsColor)
{
    BuildWarnings warnings;

    EXPECT_TRUE(takeWarnings(warnings, "/a/x.cpp:1:1: \x1b[01;35m\x1b[Kwarning: \x1b[m\x1b[Kfirst"));
    EXPECT_FALSE(takeWarnings(warnings, "/a/x.cpp:1:1: note: nothing\n"));
    EXPECT_TRUE(takeWarnings(warnings, "/a/y.cpp:1:1: warning: second\n"));

    EXPECT_EQ(warnings.count, 2);
    EXPECT_EQ(warnings.text, "/a/x.cpp:1:1: warning: first\n/a/y.cpp:1:1: warning: second\n");
}

TEST(DependencyWarningsTest, TellsWhetherOutputHoldsAWarning)
{
    EXPECT_TRUE(holdsWarnings("/a/x.cpp:1:1: \x1b[01;35m\x1b[Kwarning: \x1b[m\x1b[Kfirst\n"));
    EXPECT_FALSE(holdsWarnings("/a/x.cpp:1:1: note: nothing\n"));
}

TEST(DependencyWarningsTest, KeepsTheWarningsInAFile)
{
    const TempDirectory temp;

    EXPECT_FALSE(keepWarnings(temp.path() / "warnings.txt", BuildWarnings{ .count = 1, .text = "first\n" }));
    EXPECT_FALSE(keepWarnings(temp.path() / "warnings.txt", BuildWarnings{ .count = 2, .text = "second\n" }));

    EXPECT_EQ(temp.readFile("warnings.txt"), "second\n");
}

TEST(DependencyWarningsTest, RemovesTheFileOfABuildThatDidNotWarn)
{
    const TempDirectory temp;
    temp.writeFile("warnings.txt", "old\n");

    EXPECT_FALSE(keepWarnings(temp.path() / "warnings.txt", BuildWarnings{}));

    EXPECT_FALSE(std::filesystem::exists(temp.path() / "warnings.txt"));
}

TEST(DependencyWarningsTest, ReturnsWhyItCannotKeepTheWarnings)
{
    const TempDirectory temp;

    EXPECT_TRUE(keepWarnings(temp.path() / "missing" / "warnings.txt", BuildWarnings{ .count = 1, .text = "first\n" }));
}

TEST(DependencyWarningsTest, SaysHowManyAndWhereTheyAre)
{
    const std::filesystem::path file = "/b/warnings.txt";

    EXPECT_EQ(renderDependencyWarnings("mylib", BuildWarnings{ .count = 1, .text = "first\n" }, file, {}), "warning: the compiler warned 1 time in the dependency 'mylib'\nhint: read what it wrote in '/b/warnings.txt'\n");
    EXPECT_EQ(renderDependencyWarnings("mylib", BuildWarnings{ .count = 2, .text = "second\n" }, file, {}), "warning: the compiler warned 2 times in the dependency 'mylib'\nhint: read what it wrote in '/b/warnings.txt'\n");
}

TEST(DependencyWarningsTest, SaysNothingWithoutWarnings)
{
    EXPECT_TRUE(renderDependencyWarnings("mylib", BuildWarnings{}, "/b/warnings.txt", {}).empty());
}

TEST(DependencyWarningsTest, WritesTheWarningsFirstWhenTheyCannotBeKept)
{
    const std::error_code cause = std::make_error_code(std::errc::no_such_file_or_directory);

    EXPECT_EQ(renderDependencyWarnings("mylib", BuildWarnings{ .count = 1, .text = "first\n" }, "/b/warnings.txt", cause),
              "first\nwarning: the compiler warned 1 time in the dependency 'mylib'\nnote: cannot write them to '/b/warnings.txt': " + cause.message() + "\n");
}

TEST(DependencyWarningsTest, ReportsWhereTheWarningsWereKept)
{
    const TempDirectory temp;
    std::ostringstream out;

    reportWarnings(out, temp.path(), "mylib", BuildWarnings{ .count = 1, .text = "first\n" });

    EXPECT_EQ(out.str(), "warning: the compiler warned 1 time in the dependency 'mylib'\nhint: read what it wrote in '" + (temp.path() / "warnings.txt").string() + "'\n");
    EXPECT_EQ(temp.readFile("warnings.txt"), "first\n");
}

TEST(DependencyWarningsTest, ReportsNothingForABuildThatDidNotWarn)
{
    const TempDirectory temp;
    temp.writeFile("warnings.txt", "old\n");
    std::ostringstream out;

    reportWarnings(out, temp.path(), "mylib", BuildWarnings{});

    EXPECT_TRUE(out.str().empty());
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "warnings.txt"));
}

TEST(DependencyWarningsTest, WritesTheWarningsItCannotKeep)
{
    const TempDirectory temp;
    std::ostringstream out;

    reportWarnings(out, temp.path() / "missing", "mylib", BuildWarnings{ .count = 1, .text = "first\n" });

    EXPECT_TRUE(out.str().starts_with("first\nwarning: the compiler warned 1 time in the dependency 'mylib'\nnote: cannot write them to '")) << out.str();
}
