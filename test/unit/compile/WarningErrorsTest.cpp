#include "compile/WarningErrors.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace scrap::Compile;

using Flags = std::vector<std::string>;

TEST(WarningErrorsTest, LeavesOutTheFlagsThatMakeErrorsOfWarnings)
{
    EXPECT_EQ(withoutWarningErrors({ "-Werror", "-O2", "-pedantic-errors", "--pedantic-errors" }), (Flags{ "-O2" }));
}

TEST(WarningErrorsTest, KeepsTheWarningAFlagMakesAnErrorOf)
{
    EXPECT_EQ(withoutWarningErrors({ "-Werror=conversion", "-Werror=format=2" }), (Flags{ "-Wconversion", "-Wformat=2" }));
}

TEST(WarningErrorsTest, KeepsEveryOtherFlagInItsOrder)
{
    const Flags flags{ "-Wconversion", "-Wno-error=shadow", "-Wno-error", "-fno-rtti", "-DX=-Werror", "-pedantic" };

    EXPECT_EQ(withoutWarningErrors(flags), flags);
}

TEST(WarningErrorsTest, NamesTheWarningsGccMadeErrors)
{
    EXPECT_EQ(warningsMadeErrors("a.cpp:1:1: error: unused variable 'x' [-Werror=unused-variable]\n"
                                 "a.cpp:2:1: error: format '%s' expects 'char*' [-Werror=format=]\n"
                                 "a.cpp:3:1: error: unused variable 'y' [-Werror=unused-variable]\n"
                                 "cc1plus: all warnings being treated as errors\n"),
              (Flags{ "unused-variable", "format=" }));
}

TEST(WarningErrorsTest, NamesTheWarningsClangMadeErrors)
{
    EXPECT_EQ(warningsMadeErrors("a.cpp:1:1: error: unused variable 'x' [-Werror,-Wunused-variable]\n"
                                 "a.cpp:2:2: error: careful [-Werror,-W#warnings]\n"),
              (Flags{ "unused-variable", "#warnings" }));
}

TEST(WarningErrorsTest, NamesNoWarningThatIsNoError)
{
    EXPECT_TRUE(warningsMadeErrors("g++ -Werror=shadow -c a.cpp\n"
                                   "a.cpp:1:1: warning: unused variable 'x' [-Wunused-variable]\n"
                                   "a.cpp:2:1: error: expected ';'\n"
                                   "a.cpp:3:1: error: something [-Werror]\n")
                    .empty());
}
