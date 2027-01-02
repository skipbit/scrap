#include "process/ProgramReplacement.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

using scrap::Process::replaceProgram;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * Replace this process with @p arguments, and end it with a status of its own
 * when that fails.
 */
[[noreturn]] void replaceOrFail(const std::vector<std::string>& arguments)
{
    static_cast<void>(replaceProgram(arguments));
    std::_Exit(99);
}

}  // namespace

TEST(ProgramReplacementTest, ThisProcessEndsAsTheProgramDoes)
{
    EXPECT_EXIT(replaceOrFail({ "/bin/sh", "-c", "exit 7" }), ::testing::ExitedWithCode(7), "");
    EXPECT_EXIT(replaceOrFail({ "/bin/sh", "-c", "kill -TERM $$" }), ::testing::KilledBySignal(SIGTERM), "");
}

TEST(ProgramReplacementTest, EachArgumentReachesTheProgramAsWritten)
{
    EXPECT_EXIT(replaceOrFail({ "/bin/sh", "-c", "printf '[%s]' \"$@\" >&2", "sh", "a b", "", "$HOME", "--" }),
                ::testing::ExitedWithCode(0),
                "\\[a b\\]\\[\\]\\[\\$HOME\\]\\[--\\]");
}

TEST(ProgramReplacementTest, WritesOutWhatTheStreamsHoldFirst)
{
    const auto holdAndReplace = [] {
        // The test reads standard error, which holds nothing back, so standard
        // output, which does, is sent there.
        ::dup2(STDERR_FILENO, STDOUT_FILENO);
        std::fputs("held ", stdout);
        replaceOrFail({ "/bin/sh", "-c", "echo told >&2" });
    };

    EXPECT_EXIT(holdAndReplace(), ::testing::ExitedWithCode(0), "held told");
}

TEST(ProgramReplacementTest, TellsWhyAProgramCannotBeStarted)
{
    const TempDirectory temp;

    EXPECT_EQ(replaceProgram({ (temp.path() / "missing").string() }), std::errc::no_such_file_or_directory);
    EXPECT_EQ(replaceProgram({}), std::errc::invalid_argument);
}
