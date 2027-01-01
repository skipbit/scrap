#include "toolchain/CompilerMacros.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

using namespace scrap::Toolchain;
using scrap::TestSupport::TempDirectory;

TEST(CompilerMacrosTest, AsksTheCompilerToReadTheSource)
{
    const TempDirectory temp;
    const auto compiler = temp.writeScript("c++", "echo \"$@\"\n");

    EXPECT_EQ(askCompilerMacros(compiler, "c", { "-isystem", "a b" }, "c.c"), "-isystem a b -dM -E -x c c.c\n");
}

TEST(CompilerMacrosTest, TellsNothingWhenTheCompilerCannotAnswer)
{
    const TempDirectory temp;
    const auto failing = temp.writeScript("c++", "echo '#define A 1'\nexit 1\n");

    EXPECT_EQ(askCompilerMacros(failing, "c++", {}, "/dev/null"), std::nullopt);
    EXPECT_EQ(askCompilerMacros(temp.path() / "missing", "c++", {}, "/dev/null"), std::nullopt);
}

TEST(CompilerMacrosTest, ReadsTheValueOfTheMacroNamed)
{
    const std::string macros = "#define AB 1\n#define A 23\n#define TEXT some text\n";

    EXPECT_EQ(macroValue(macros, "A"), "23");
    EXPECT_EQ(macroValue(macros, "TEXT"), "some text");
    EXPECT_EQ(macroValue(macros, "B"), std::nullopt);
    EXPECT_EQ(macroNumber(macros, "A"), 23);
    EXPECT_EQ(macroNumber(macros, "TEXT"), std::nullopt);
    EXPECT_EQ(macroNumber(macros, "B"), std::nullopt);
    EXPECT_EQ(macroNumber("#define ZERO 0\n", "ZERO"), 0);
    EXPECT_EQ(macroValue("#define EMPTY\n", "EMPTY"), std::nullopt);
}
