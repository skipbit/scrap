#include "compile/CompilerDiagnostics.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using scrap::Compile::countWarnings;
using scrap::Compile::warningsMadeErrors;

using Flags = std::vector<std::string>;

TEST(CompilerDiagnosticsTest, CountsEachDiagnosticOnce)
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

TEST(CompilerDiagnosticsTest, CountsWarningsOfTheCompilerItself)
{
    EXPECT_EQ(countWarnings("warning: unknown warning option '-Wnone' [-Wunknown-warning-option]\n"
                            "cc1plus: warning: command-line option '-Wjump-misses-init' is valid for C/ObjC but not for C++"),
              2);
}

TEST(CompilerDiagnosticsTest, CountsNoneInQuotedSource)
{
    EXPECT_EQ(countWarnings("/a/x.cpp:2:5: note: in this call\n"
                            "    2 |     log(\"x: warning: y\");\n"),
              0);
    EXPECT_EQ(countWarnings(""), 0);
}

TEST(CompilerDiagnosticsTest, NamesTheWarningsGccMadeErrors)
{
    EXPECT_EQ(warningsMadeErrors("a.cpp:1:1: error: unused variable 'x' [-Werror=unused-variable]\n"
                                 "a.cpp:2:1: error: format '%s' expects 'char*' [-Werror=format=]\n"
                                 "a.cpp:3:1: error: unused variable 'y' [-Werror=unused-variable]\n"
                                 "cc1plus: all warnings being treated as errors\n"),
              (Flags{ "unused-variable", "format=" }));
}

TEST(CompilerDiagnosticsTest, NamesTheWarningsClangMadeErrors)
{
    EXPECT_EQ(warningsMadeErrors("a.cpp:1:1: error: unused variable 'x' [-Werror,-Wunused-variable]\n"
                                 "a.cpp:2:2: error: careful [-Werror,-W#warnings]\n"),
              (Flags{ "unused-variable", "#warnings" }));
}

TEST(CompilerDiagnosticsTest, NamesNoWarningThatIsNoError)
{
    EXPECT_TRUE(warningsMadeErrors("g++ -Werror=shadow -c a.cpp\n"
                                   "a.cpp:1:1: warning: unused variable 'x' [-Wunused-variable]\n"
                                   "a.cpp:2:1: error: expected ';'\n"
                                   "a.cpp:3:1: error: something [-Werror]\n")
                    .empty());
}
