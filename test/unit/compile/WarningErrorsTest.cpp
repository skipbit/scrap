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
