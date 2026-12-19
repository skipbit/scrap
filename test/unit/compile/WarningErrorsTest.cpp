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

TEST(WarningErrorsTest, KeepsTheWarningTheOlderFormNames)
{
    EXPECT_EQ(withoutWarningErrors({ "-Werror-implicit-function-declaration" }), (Flags{ "-Wimplicit-function-declaration" }));
}

TEST(WarningErrorsTest, LeavesOutTheOptionThatForwardsAFlagItLeavesOut)
{
    EXPECT_EQ(withoutWarningErrors({ "-Xclang", "-Werror", "-O2", "-Xpreprocessor", "-pedantic-errors", "-Xclang", "-Werror=shadow" }), (Flags{ "-O2", "-Xclang", "-Wshadow" }));
}

TEST(WarningErrorsTest, KeepsEveryOtherFlagInItsOrder)
{
    const Flags flags{ "-Wconversion", "-Wno-error=shadow", "-Wno-error", "-fno-rtti", "-DX=-Werror", "-pedantic" };

    EXPECT_EQ(withoutWarningErrors(flags), flags);
}
