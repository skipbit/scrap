#include "process/Subprocess.h"

#include "support/Fifo.h"
#include "support/HeldPipe.h"
#include "support/ScopedVariable.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <vector>

using namespace scrap::Process;
using scrap::TestSupport::HeldPipe;
using scrap::TestSupport::makeFifoNobodyWrites;
using scrap::TestSupport::ScopedVariable;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * A command line that runs @p script in the system shell.
 */
std::vector<std::string> shell(const std::string& script)
{
    return { "/bin/sh", "-c", script };
}

/**
 * Options that read back @p capture from a program run in @p directory and
 * wait for it to end.
 */
RunOptions reading(OutputCapture capture, const std::filesystem::path& directory = {})
{
    return { .workingDirectory = directory, .capture = capture, .group = ProcessGroup::Caller, .timeout = std::nullopt, .outputLimit = std::nullopt, .environment = {} };
}

/**
 * Options that give a program run in @p directory a group of its own and
 * stop it once a short time has run out.
 */
RunOptions stoppedSoon(const std::filesystem::path& directory)
{
    return { .workingDirectory = directory, .capture = OutputCapture::StandardOutput, .group = ProcessGroup::Own, .timeout = std::chrono::milliseconds{ 100 }, .outputLimit = std::nullopt, .environment = {} };
}

/**
 * Options that hand a program the caller's streams and wait for it to end.
 */
RunOptions atTheTerminal()
{
    return { .workingDirectory = {}, .capture = OutputCapture::Terminal, .group = ProcessGroup::Caller, .timeout = std::nullopt, .outputLimit = std::nullopt, .environment = {} };
}

/**
 * How a copy of this process that exits with what @p work returns ended, as
 * waitpid reports it.
 */
int endOfACopyThatDoes(const std::function<int()>& work)
{
    const pid_t copy = ::fork();
    if (copy == 0) {
        ::_exit(work());
    }
    int status = 0;
    EXPECT_GT(copy, 0);
    EXPECT_EQ(::waitpid(copy, &status, 0), copy);
    return status;
}

/**
 * Puts a pipe in place of one of this process's streams while it lives, and
 * puts the stream back once it goes.
 */
class ReplacedStream {
public:
    explicit ReplacedStream(int stream)
        : _stream(stream)
        , _saved(::dup(stream))
    {
        std::fflush(nullptr);
        EXPECT_EQ(::pipe(_ends.data()), 0);
        ::dup2(stream == STDIN_FILENO ? _ends[0] : _ends[1], stream);
    }

    ReplacedStream(const ReplacedStream&) = delete;
    ReplacedStream& operator=(const ReplacedStream&) = delete;
    ReplacedStream(ReplacedStream&&) = delete;
    ReplacedStream& operator=(ReplacedStream&&) = delete;

    ~ReplacedStream()
    {
        restore();
        ::close(_ends[0]);
        ::close(_ends[1]);
    }

    /**
     * Put the stream back, so what was written to the pipe can be read to
     * its end.
     */
    void restore()
    {
        if (_saved >= 0) {
            ::dup2(_saved, _stream);
            ::close(_saved);
            _saved = -1;
        }
    }

    /**
     * Write @p text for a program that reads the replaced input.
     */
    void write(const std::string& text) const
    {
        EXPECT_EQ(::write(_ends[1], text.data(), text.size()), static_cast<ssize_t>(text.size()));
    }

    /**
     * What was written to the replaced output, once it has been put back.
     */
    std::string written()
    {
        ::close(_ends[1]);
        _ends[1] = -1;
        std::string text;
        std::array<char, 256> buffer{};
        for (ssize_t count = ::read(_ends[0], buffer.data(), buffer.size()); count > 0; count = ::read(_ends[0], buffer.data(), buffer.size())) {
            text.append(buffer.data(), static_cast<std::size_t>(count));
        }
        return text;
    }

private:
    int _stream;
    int _saved;
    std::array<int, 2> _ends{ -1, -1 };
};

}  // namespace

/**
 * Standard output is read back and standard error is left out.
 */
TEST(SubprocessTest, ReadsStandardOutputAlone)
{
    const auto completion = runProgram(shell("printf out; printf err >&2"), reading(OutputCapture::StandardOutput));

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "out");
    EXPECT_EQ(completion->exitCode, 0);
}

/**
 * The caller is told of the start while the program still runs.
 */
TEST(SubprocessTest, TellsThatTheProgramStartedBeforeItEnds)
{
    const TempDirectory temp;
    const auto file = temp.path() / "go";
    int told = 0;
    RunOptions options = reading(OutputCapture::StandardOutput);
    options.timeout = std::chrono::seconds{ 10 };
    options.onStarted = [&] {
        ++told;
        std::ofstream{ file } << "";
    };

    const auto completion = runProgram(shell("until [ -e '" + file.string() + "' ]; do sleep 0.01; done; printf went"), options);

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "went");
    EXPECT_EQ(told, 1);
}

TEST(SubprocessTest, TellsOfNoStartWhenTheProgramCannotBeStarted)
{
    int told = 0;
    RunOptions options = reading(OutputCapture::StandardOutput);
    options.onStarted = [&told] {
        ++told;
    };

    EXPECT_FALSE(runProgram({ "/nonexistent/program" }, options).has_value());

    EXPECT_EQ(told, 0);
}

/**
 * Both streams are read together, in the order the program wrote them.
 */
TEST(SubprocessTest, ReadsBothStreamsInTheOrderWritten)
{
    const auto completion = runProgram(shell("printf a; printf b >&2; printf c"), reading(OutputCapture::Combined));

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "abc");
}

/**
 * A program that exits reports its exit code and no signal.
 */
TEST(SubprocessTest, ReportsTheExitCode)
{
    const auto completion = runProgram(shell("exit 3"), reading(OutputCapture::Combined));

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->exitCode, 3);
    EXPECT_FALSE(completion->signal.has_value());
}

/**
 * A program a signal stops reports the signal and no exit code.
 */
TEST(SubprocessTest, ReportsTheSignalThatStoppedIt)
{
    const auto completion = runProgram(shell("kill -KILL $$"), reading(OutputCapture::Combined));

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->signal, SIGKILL);
    EXPECT_FALSE(completion->exitCode.has_value());
}

/**
 * The program runs in the directory given.
 */
TEST(SubprocessTest, RunsInTheDirectoryGiven)
{
    const TempDirectory temp;

    const auto completion = runProgram(shell("pwd -P"), reading(OutputCapture::StandardOutput, temp.path()));

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, std::filesystem::canonical(temp.path()).string() + "\n");
}

/**
 * Each argument reaches the program as written: no shell splits or expands
 * it on the way.
 */
TEST(SubprocessTest, PassesEachArgumentAsWritten)
{
    const std::vector<std::string> arguments{ "/bin/sh", "-c", R"(printf '%s|' "$@")", "sh", "a b", "", "$HOME", "-c" };

    const auto completion = runProgram(arguments, reading(OutputCapture::StandardOutput));

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "a b||$HOME|-c|");
}

/**
 * A program inherits every variable but those withheld by their whole name.
 */
TEST(SubprocessTest, WithholdsTheVariablesNamed)
{
    const ScopedVariable withheld{ "SCRAP_TEST", "withheld" };
    const ScopedVariable longer{ "SCRAP_TEST_LONGER", "longer" };
    const ScopedVariable shorter{ "SCRAP_TES", "shorter" };
    RunOptions options = reading(OutputCapture::StandardOutput);
    const auto script = shell(R"(printf '%s|' "${SCRAP_TEST-unset}" "$SCRAP_TEST_LONGER" "$SCRAP_TES")");

    const auto inherited = runProgram(script, options);
    options.environment.withheld = { "SCRAP_TEST" };
    const auto completion = runProgram(script, options);

    ASSERT_TRUE(inherited.has_value());
    EXPECT_EQ(inherited->output, "withheld|longer|shorter|");
    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "unset|longer|shorter|");
}

/**
 * A variable given to a program is set whether or not the caller has one of
 * the same name.
 */
TEST(SubprocessTest, SetsTheVariablesGiven)
{
    const ScopedVariable replaced{ "SCRAP_TEST", "inherited" };
    const ScopedVariable longer{ "SCRAP_TEST_LONGER", "longer" };
    RunOptions options = reading(OutputCapture::StandardOutput);
    options.environment.given = { "SCRAP_TEST=a=b", "SCRAP_TEST_NEW=" };

    const auto completion = runProgram({ "/usr/bin/env" }, options);

    ASSERT_TRUE(completion.has_value());
    const std::string output = "\n" + completion->output;
    EXPECT_TRUE(output.contains("\nSCRAP_TEST=a=b\n")) << output;
    EXPECT_TRUE(output.contains("\nSCRAP_TEST_NEW=\n")) << output;
    EXPECT_TRUE(output.contains("\nSCRAP_TEST_LONGER=longer\n")) << output;
    EXPECT_FALSE(output.contains("inherited")) << output;
}

/**
 * Nothing is read from the caller's standard input, so a program that reads
 * it finds it empty instead of waiting.
 */
TEST(SubprocessTest, GivesTheProgramNoInput)
{
    const auto completion = runProgram(shell("cat; printf done"), reading(OutputCapture::StandardOutput));

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "done");
}

/**
 * A program that is not there is reported with the system's reason.
 */
TEST(SubprocessTest, ReportsAProgramThatCannotBeStarted)
{
    const TempDirectory temp;
    const std::string absent = (temp.path() / "absent").string();

    const auto completion = runProgram({ absent }, reading(OutputCapture::Combined));

    ASSERT_FALSE(completion.has_value());
    EXPECT_EQ(completion.error(), std::errc::no_such_file_or_directory);
}

/**
 * An empty command line names no program.
 */
TEST(SubprocessTest, RefusesAnEmptyCommandLine)
{
    const auto completion = runProgram({}, reading(OutputCapture::Combined));

    ASSERT_FALSE(completion.has_value());
    EXPECT_EQ(completion.error(), std::errc::invalid_argument);
}

/**
 * A program that ends before its time runs out is not stopped.
 */
TEST(SubprocessTest, LeavesAProgramThatEndsInTimeAlone)
{
    RunOptions options = reading(OutputCapture::StandardOutput);
    options.timeout = std::chrono::seconds{ 30 };

    const auto completion = runProgram(shell("printf done"), options);

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "done");
    EXPECT_EQ(completion->exitCode, 0);
    EXPECT_FALSE(completion->timedOut);
}

/**
 * A program still running when its time runs out is killed and reported as
 * having run out of time, with neither an exit code nor a signal. The
 * program waits on a FIFO nothing writes to, so only the timeout can end it.
 */
TEST(SubprocessTest, StopsAProgramWhoseTimeRunsOut)
{
    const TempDirectory temp;
    makeFifoNobodyWrites(temp.path());

    const auto completion = runProgram(shell("read line < never"), stoppedSoon(temp.path()));

    ASSERT_TRUE(completion.has_value());
    EXPECT_TRUE(completion->timedOut);
    EXPECT_FALSE(completion->exitCode.has_value());
    EXPECT_FALSE(completion->signal.has_value());
}

/**
 * A program in the caller's process group is killed alone once its time runs
 * out, which leaves the caller, and so this test, running.
 */
TEST(SubprocessTest, StopsAProgramInTheCallersGroupWhoseTimeRunsOut)
{
    const TempDirectory temp;
    makeFifoNobodyWrites(temp.path());
    RunOptions options = reading(OutputCapture::StandardOutput, temp.path());
    options.timeout = std::chrono::milliseconds{ 100 };

    const auto completion = runProgram(shell("read line < never"), options);

    ASSERT_TRUE(completion.has_value());
    EXPECT_TRUE(completion->timedOut);
    EXPECT_FALSE(completion->exitCode.has_value());
    EXPECT_FALSE(completion->signal.has_value());
}

/**
 * A program in the caller's process group that has closed its output is
 * still waited for until its time runs out, and is then killed alone.
 */
TEST(SubprocessTest, StopsAProgramInTheCallersGroupThatClosedItsOutput)
{
    const TempDirectory temp;
    makeFifoNobodyWrites(temp.path());
    RunOptions options = reading(OutputCapture::StandardOutput, temp.path());
    options.timeout = std::chrono::milliseconds{ 100 };

    const auto completion = runProgram(shell("exec >&-; read line < never"), options);

    ASSERT_TRUE(completion.has_value());
    EXPECT_TRUE(completion->timedOut);
    EXPECT_FALSE(completion->exitCode.has_value());
    EXPECT_FALSE(completion->signal.has_value());
}

/**
 * A program in a group of its own is stopped with the programs it started.
 * The one it starts holds the write end of a pipe; the read end reaches its
 * end once every holder is gone.
 */
TEST(SubprocessTest, StopsWhatAProgramStartedWithIt)
{
    const TempDirectory temp;
    makeFifoNobodyWrites(temp.path());
    HeldPipe held;

    const auto completion = runProgram(shell("(read line < never) & read line < never"), stoppedSoon(temp.path()));
    held.releaseWriteEnd();

    ASSERT_TRUE(completion.has_value());
    EXPECT_TRUE(completion->timedOut);
    EXPECT_TRUE(held.comesToItsEnd());
}

/**
 * A program that exits while what it started still holds its output open is
 * stopped with what it started once the time runs out, and is reported as
 * having run out of time rather than by its own exit.
 */
TEST(SubprocessTest, StopsWhatAProgramLeftHoldingItsOutput)
{
    const TempDirectory temp;
    makeFifoNobodyWrites(temp.path());
    HeldPipe held;

    const auto completion = runProgram(shell("(read line < never) & exit 0"), stoppedSoon(temp.path()));
    held.releaseWriteEnd();

    ASSERT_TRUE(completion.has_value());
    EXPECT_TRUE(completion->timedOut);
    EXPECT_FALSE(completion->exitCode.has_value());
    EXPECT_FALSE(completion->signal.has_value());
    EXPECT_TRUE(held.comesToItsEnd());
}

/**
 * A program in a group of its own that ends in time is reported by its own
 * exit, and what it left running is stopped.
 */
TEST(SubprocessTest, StopsWhatAProgramLeftRunning)
{
    const TempDirectory temp;
    makeFifoNobodyWrites(temp.path());
    HeldPipe held;
    RunOptions options = stoppedSoon(temp.path());
    options.timeout = std::chrono::seconds{ 30 };

    const auto completion = runProgram(shell("(read line < never) > /dev/null & exit 3"), options);
    held.releaseWriteEnd();

    ASSERT_TRUE(completion.has_value());
    EXPECT_FALSE(completion->timedOut);
    EXPECT_EQ(completion->exitCode, 3);
    EXPECT_TRUE(held.comesToItsEnd());
}

/**
 * A program in a group of its own is stopped with what it started when a
 * signal ends the caller, one the caller cannot catch included. The program
 * sends the signal itself, so the caller is sure to be waiting for it.
 */
TEST(SubprocessTest, StopsAProgramWhoseCallerIsStopped)
{
    for (const int signal : { SIGINT, SIGTERM, SIGHUP, SIGKILL }) {
        SCOPED_TRACE(signal);
        const TempDirectory temp;
        makeFifoNobodyWrites(temp.path());
        HeldPipe held;
        RunOptions options = stoppedSoon(temp.path());
        options.timeout = std::nullopt;

        const int status = endOfACopyThatDoes([&] {
            ::signal(signal, SIG_DFL);
            return runProgram(shell("(read line < never) & kill -" + std::to_string(signal) + " $PPID; read line < never"), options).has_value() ? 0 : 1;
        });
        held.releaseWriteEnd();

        ASSERT_TRUE(WIFSIGNALED(status));
        EXPECT_EQ(WTERMSIG(status), signal);
        EXPECT_TRUE(held.comesToItsEnd());
    }
}

/**
 * A program that signals its whole group and ignores the signal itself is
 * still stopped when its caller ends.
 */
TEST(SubprocessTest, StopsAProgramThatSignalledItsGroupWhenItsCallerIsStopped)
{
    for (const int signal : { SIGINT, SIGTERM, SIGHUP }) {
        SCOPED_TRACE(signal);
        const TempDirectory temp;
        makeFifoNobodyWrites(temp.path());
        HeldPipe held;
        RunOptions options = stoppedSoon(temp.path());
        options.timeout = std::nullopt;
        const std::string number = std::to_string(signal);

        const int status = endOfACopyThatDoes([&] {
            return runProgram(shell("trap '' " + number + "; kill -" + number + " 0; kill -KILL $PPID; read line < never"), options).has_value() ? 0 : 1;
        });
        held.releaseWriteEnd();

        ASSERT_TRUE(WIFSIGNALED(status));
        EXPECT_EQ(WTERMSIG(status), SIGKILL);
        EXPECT_TRUE(held.comesToItsEnd());
    }
}

/**
 * A program that moves to another process group is stopped when its time runs
 * out, with what it started there.
 */
TEST(SubprocessTest, StopsAProgramThatLeftItsGroupWhenItsTimeRunsOut)
{
    const TempDirectory temp;
    makeFifoNobodyWrites(temp.path());
    HeldPipe held;

    const auto completion = runProgram({ SCRAP_TEST_LEAVE_GROUP, "/bin/sh", "-c", "(read line < never) & read line < never" }, stoppedSoon(temp.path()));
    held.releaseWriteEnd();

    ASSERT_TRUE(completion.has_value());
    EXPECT_TRUE(completion->timedOut);
    EXPECT_TRUE(held.comesToItsEnd());
}

/**
 * A program in a group of its own runs to its end when the caller was started
 * with its standard input closed. It takes a moment to answer, so a group that
 * is stopped too early is seen.
 */
TEST(SubprocessTest, RunsAProgramInAGroupOfItsOwnForACallerWithoutInput)
{
    RunOptions options = stoppedSoon({});
    options.timeout = std::chrono::seconds{ 30 };

    const int status = endOfACopyThatDoes([&] {
        ::close(STDIN_FILENO);
        const auto completion = runProgram(shell("sleep 0.3; echo answer"), options);
        return completion.has_value() && (completion->output == "answer\n") ? 0 : 1;
    });

    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

/**
 * What a program writes is read back when the caller was started with its
 * standard streams closed.
 */
TEST(SubprocessTest, ReadsTheOutputOfAProgramForACallerWithoutStreams)
{
    const int status = endOfACopyThatDoes([] {
        ::close(STDIN_FILENO);
        ::close(STDOUT_FILENO);
        ::close(STDERR_FILENO);
        const auto completion = runProgram(shell("echo out; echo err >&2"), reading(OutputCapture::Combined));
        return completion.has_value() && (completion->output == "out\nerr\n") ? 0 : 1;
    });

    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

/**
 * Output past the limit is not read, and a program that keeps writing sees
 * its output closed rather than waiting on it.
 */
TEST(SubprocessTest, StopsReadingAtTheLimit)
{
    RunOptions options = reading(OutputCapture::StandardOutput);
    options.outputLimit = 5;

    const auto completion = runProgram(shell("yes"), options);

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "y\ny\ny");
    EXPECT_FALSE(completion->timedOut);
}

/**
 * What a program writes is in the log before it ends, after what was there.
 */
TEST(SubprocessTest, AddsWhatItReadsToTheLogAsItArrives)
{
    const TempDirectory temp;
    temp.writeFile("log", "earlier\n");
    RunOptions options = reading(OutputCapture::Combined, temp.path());
    options.log = temp.path() / "log";

    const auto completion = runProgram(shell("echo first; while ! grep -q first log; do sleep 0.01; done; echo second >&2"), options);

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->output, "first\nsecond\n");
    EXPECT_EQ(temp.readFile("log"), "earlier\nfirst\nsecond\n");
}

TEST(SubprocessTest, StartsNothingWithoutTheLogItWasGiven)
{
    const TempDirectory temp;
    RunOptions options = reading(OutputCapture::Combined, temp.path());
    options.log = temp.path() / "missing" / "log";

    const auto completion = runProgram(shell(": > ran"), options);

    ASSERT_FALSE(completion.has_value());
    EXPECT_EQ(completion.error(), std::errc::io_error);
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "ran"));
}

/**
 * A program at the terminal reads the caller's standard input.
 */
TEST(SubprocessTest, GivesAProgramAtTheTerminalTheCallersInput)
{
    ReplacedStream input{ STDIN_FILENO };
    input.write("hello\n");

    const auto completion = runProgram(shell(R"(read line; [ "$line" = hello ] && exit 7)"), atTheTerminal());
    input.restore();

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->exitCode, 7);
}

/**
 * A program at the terminal writes to the caller's standard output and
 * standard error, and nothing is read back.
 */
TEST(SubprocessTest, LeavesTheOutputOfAProgramAtTheTerminalToTheCaller)
{
    ReplacedStream output{ STDOUT_FILENO };
    ReplacedStream error{ STDERR_FILENO };

    const auto completion = runProgram(shell("printf out; printf err >&2"), atTheTerminal());
    output.restore();
    error.restore();

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->exitCode, 0);
    EXPECT_EQ(completion->output, "");
    EXPECT_EQ(output.written(), "out");
    EXPECT_EQ(error.written(), "err");
}

/**
 * An interrupt and a quit sent while a program is at the terminal leave the
 * caller running, and the caller's handling of both is put back afterwards.
 */
TEST(SubprocessTest, KeepsTheCallerThroughAnInterruptWhileAProgramIsAtTheTerminal)
{
    struct sigaction before { };
    ASSERT_EQ(::sigaction(SIGINT, nullptr, &before), 0);

    const auto completion = runProgram(shell("kill -INT $PPID; kill -QUIT $PPID; exit 0"), atTheTerminal());

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->exitCode, 0);
    struct sigaction after { };
    ASSERT_EQ(::sigaction(SIGINT, nullptr, &after), 0);
    EXPECT_EQ(after.sa_handler, before.sa_handler);
}

/**
 * A program at the terminal is stopped by an interrupt, even though the
 * caller ignores it meanwhile.
 */
TEST(SubprocessTest, LetsAnInterruptStopAProgramAtTheTerminal)
{
    const auto completion = runProgram(shell("kill -INT $$; exit 0"), atTheTerminal());

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->signal, SIGINT);
}

/**
 * A program at the terminal is stopped by a quit, even though the caller
 * ignores it meanwhile.
 */
TEST(SubprocessTest, LetsAQuitStopAProgramAtTheTerminal)
{
    // bash, which is /bin/sh on some systems, ignores a quit itself, so the
    // shell hands its process over to kill. No core file is left behind.
    const auto completion = runProgram(shell("ulimit -c 0; exec kill -QUIT $$"), atTheTerminal());

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->signal, SIGQUIT);
}

/**
 * What the caller's C streams hold is written out before the program at the
 * terminal writes, so the two come out in the order they were written.
 */
TEST(SubprocessTest, WritesWhatTheCallerHeldBeforeAProgramAtTheTerminal)
{
    ReplacedStream output{ STDOUT_FILENO };
    std::fputs("caller ", stdout);

    const auto completion = runProgram(shell("printf program"), atTheTerminal());
    std::fflush(stdout);
    output.restore();

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(output.written(), "caller program");
}

/**
 * An interrupt the caller was started with ignored stays ignored in the
 * program at the terminal, as it does for a shell's background job.
 */
TEST(SubprocessTest, LeavesAnInterruptTheCallerIgnoresIgnoredInAProgramAtTheTerminal)
{
    struct sigaction ignore { };
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    struct sigaction before { };
    ASSERT_EQ(::sigaction(SIGINT, &ignore, &before), 0);

    const auto completion = runProgram(shell("kill -INT $$; exit 5"), atTheTerminal());
    ::sigaction(SIGINT, &before, nullptr);

    ASSERT_TRUE(completion.has_value());
    EXPECT_EQ(completion->exitCode, 5);
}

/**
 * A program at the terminal outside the caller's process group would stop at
 * its first read from the terminal, so it is refused before it starts.
 */
TEST(SubprocessTest, RefusesAProgramAtTheTerminalInAGroupOfItsOwn)
{
    RunOptions options = atTheTerminal();
    options.group = ProcessGroup::Own;

    const auto completion = runProgram(shell("exit 0"), options);

    ASSERT_FALSE(completion.has_value());
    EXPECT_EQ(completion.error(), std::errc::invalid_argument);
}
