#include "compile/WarningCount.h"

#include <gtest/gtest.h>

using scrap::Compile::countWarnings;

TEST(WarningCountTest, CountsEachDiagnosticOnce)
{
    EXPECT_EQ(countWarnings("In file included from /a/x.cpp:1:\n"
                            "/a/x.h: In function 'int f(int)':\n"
                            "/a/x.h:2:11: warning: unused parameter 'b' [-Wunused-parameter]\n"
                            "    2 | int f(int b) { return 1; }\n"
                            "      |       ~~~~^\n"
                            "/a/x.cpp:2:19: warning: unused variable 'c' [-Wunused-variable]\n"
                            "/a/x.cpp:1:1: note: declared here\n"
                            "2 warnings generated.\n"),
              2);
}

TEST(WarningCountTest, CountsWarningsOfTheCompilerItself)
{
    EXPECT_EQ(countWarnings("warning: unknown warning option '-Wnone' [-Wunknown-warning-option]\n"
                            "cc1plus: warning: command-line option '-Wjump-misses-init' is valid for C/ObjC but not for C++"),
              2);
}

TEST(WarningCountTest, CountsNoneInQuotedSource)
{
    EXPECT_EQ(countWarnings("/a/x.cpp:2:5: note: in this call\n"
                            "    2 |     log(\"x: warning: y\");\n"),
              0);
    EXPECT_EQ(countWarnings(""), 0);
}
