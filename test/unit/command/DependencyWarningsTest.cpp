#include "command/DependencyWarnings.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <sstream>
#include <string>

using scrap::Command::BuildWarnings;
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

TEST(DependencyWarningsTest, SaysHowManyAndWhereTheyAre)
{
    const TempDirectory temp;
    const std::string file = (temp.path() / "warnings.txt").string();
    std::ostringstream one;
    std::ostringstream several;

    reportWarnings(one, temp.path(), "mylib", BuildWarnings{ .count = 1, .text = "first\n" });
    reportWarnings(several, temp.path(), "mylib", BuildWarnings{ .count = 2, .text = "second\n" });

    EXPECT_EQ(one.str(), "warning: the compiler warned 1 time in the dependency 'mylib'\nhint: read what it wrote in '" + file + "'\n");
    EXPECT_EQ(several.str(), "warning: the compiler warned 2 times in the dependency 'mylib'\nhint: read what it wrote in '" + file + "'\n");
    EXPECT_EQ(temp.readFile("warnings.txt"), "second\n");
}

TEST(DependencyWarningsTest, RemovesTheFileOfABuildThatWarned)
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
