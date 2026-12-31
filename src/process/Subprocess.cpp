#include "process/Subprocess.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>  // IWYU pragma: keep
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <ostream>
#include <poll.h>
#include <ranges>
// <csignal> does not reliably resolve killpg()/SIGKILL for include-cleaner on
// all platforms; <signal.h> is the POSIX header that actually declares them.
// NOLINTNEXTLINE(hicpp-deprecated-headers,modernize-deprecated-headers)
#include <signal.h>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <sys/wait.h>
#include <system_error>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

#if defined(__APPLE__)
// NOLINTNEXTLINE(misc-include-cleaner) - only pulled in on Darwin, guarded by __APPLE__
#include <crt_externs.h>  // _NSGetEnviron(): the only correct way to reach environ on Darwin
#include <mutex>
#define environ (*_NSGetEnviron())
#endif

namespace scrap::Process {

namespace {

constexpr std::size_t ReadChunkBytes = 4096;

// Pause between checks on a program that has closed its output but not yet
// exited, while its time has not run out.
constexpr int ReapPollIntervalMs = 5;

using Clock = std::chrono::steady_clock;

/**
 * Why reading a program's output stopped without an error.
 */
enum class ReadStop : std::uint8_t {
    Closed,   ///< Every holder of the other end closed it.
    Limit,    ///< The limit was read.
    Deadline  ///< The deadline passed with the other end still open.
};

/**
 * The error the last failed system call left in errno.
 */
std::error_code lastError()
{
    return { errno, std::generic_category() };
}

/**
 * A file descriptor, closed when it goes out of scope.
 */
class OwnedDescriptor {
public:
    explicit OwnedDescriptor(int descriptor)
        : _descriptor(descriptor)
    {
    }

    OwnedDescriptor(const OwnedDescriptor&) = delete;
    OwnedDescriptor& operator=(const OwnedDescriptor&) = delete;

    OwnedDescriptor(OwnedDescriptor&& other) noexcept
        : _descriptor(std::exchange(other._descriptor, -1))
    {
    }

    OwnedDescriptor& operator=(OwnedDescriptor&&) = delete;

    ~OwnedDescriptor()
    {
        close();
    }

    [[nodiscard]] int get() const
    {
        return _descriptor;
    }

    void close()
    {
        if (_descriptor >= 0) {
            ::close(_descriptor);
            _descriptor = -1;
        }
    }

private:
    int _descriptor;
};

#if defined(__APPLE__)
/**
 * Mark @p descriptor to close when a program is started, so only the copies
 * set up for the child reach it. Only Darwin needs this: it has no call that
 * creates a pipe already marked.
 */
bool closeOnExec(int descriptor)
{
    // NOLINTNEXTLINE(hicpp-signed-bitwise) - POSIX fcntl(F_GETFD) result, not a flag combination
    const int flags = ::fcntl(descriptor, F_GETFD);
    if (flags < 0) {
        return false;
    }
    return ::fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC) == 0;  // NOLINT(hicpp-signed-bitwise) - POSIX flag API
}

/**
 * Held from making a pipe until the program it is for has started. A pipe
 * is marked to close in a call of its own, so a program another thread
 * started in between would hold its write end open, and the read would wait
 * for that program too.
 */
std::mutex& startingPrograms()
{
    static std::mutex mutex;
    return mutex;
}
#endif

/**
 * Describe to posix_spawn the directory the child starts in.
 *
 * @return 0, or the error that kept the action from being recorded.
 */
#if defined(__APPLE__) && (__MAC_OS_X_VERSION_MIN_REQUIRED >= 160000)
// macOS 26, which the SDK's availability attributes call 16.0, replaces the _np call.
int recordWorkingDirectory(posix_spawn_file_actions_t& actions, const char* directory)
{
    return ::posix_spawn_file_actions_addchdir(&actions, directory);
}
#else
int recordWorkingDirectory(posix_spawn_file_actions_t& actions, const char* directory)
{
    return ::posix_spawn_file_actions_addchdir_np(&actions, directory);
}
#endif

/**
 * Describe to posix_spawn where the child's streams come from when they are
 * read back.
 *
 * @return 0, or the error of the first action that could not be recorded.
 */
int recordRedirections(posix_spawn_file_actions_t& actions, int writeEnd, OutputCapture capture)
{
    if (const int result = ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0); result != 0) {
        return result;
    }
    if (const int result = ::posix_spawn_file_actions_adddup2(&actions, writeEnd, STDOUT_FILENO); result != 0) {
        return result;
    }
    return capture == OutputCapture::Combined ? ::posix_spawn_file_actions_adddup2(&actions, writeEnd, STDERR_FILENO)
                                              : ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
}

/**
 * Describe to posix_spawn where the child's streams and working directory
 * come from.
 *
 * A child at the terminal keeps the caller's streams. The pipe is closed when
 * it starts, so the read of its output ends at once.
 *
 * @return 0, or the error of the first action that could not be recorded.
 */
int recordActions(posix_spawn_file_actions_t& actions,
                  int writeEnd,
                  OutputCapture capture,
                  const std::filesystem::path& workingDirectory)
{
    if (capture != OutputCapture::Terminal) {
        if (const int result = recordRedirections(actions, writeEnd, capture); result != 0) {
            return result;
        }
    }
    if (! workingDirectory.empty()) {
        return recordWorkingDirectory(actions, workingDirectory.c_str());
    }
    return 0;
}

/**
 * Describe to posix_spawn which process group the child starts in, and which
 * signals take their default action in it even though the caller ignores
 * them.
 *
 * @param groupId The group to start in, or none for the caller's.
 * @param defaults The signals to reset in the child, or null to reset none.
 * @return 0, or the error of the first attribute that could not be recorded.
 */
int recordAttributes(posix_spawnattr_t& attributes, std::optional<pid_t> groupId, const sigset_t* defaults)  // NOLINT(misc-include-cleaner) - sigset_t is provided by <signal.h>
{
    short flags = 0;
    if (groupId.has_value()) {
        flags = static_cast<short>(flags | POSIX_SPAWN_SETPGROUP);  // NOLINT(hicpp-signed-bitwise) - POSIX spawn flag API
    }
    if (defaults != nullptr) {
        flags = static_cast<short>(flags | POSIX_SPAWN_SETSIGDEF);  // NOLINT(hicpp-signed-bitwise) - POSIX spawn flag API
    }
    if (const int result = ::posix_spawnattr_setflags(&attributes, flags); result != 0) {
        return result;
    }
    if (groupId.has_value()) {
        if (const int result = ::posix_spawnattr_setpgroup(&attributes, *groupId); result != 0) {
            return result;
        }
    }
    if (defaults != nullptr) {
        return ::posix_spawnattr_setsigdefault(&attributes, defaults);
    }
    return 0;
}

/**
 * Ignores an interrupt and a quit from the terminal while it lives, and puts
 * back what was there before.
 */
class TerminalSignalsIgnored {
public:
    TerminalSignalsIgnored()
    {
        // NOLINTBEGIN(misc-include-cleaner) - sigaction(), SIG_IGN, SIGINT and SIGQUIT are provided by <signal.h>
        struct sigaction ignore { };
        ignore.sa_handler = SIG_IGN;
        // Darwin defines sigemptyset() and sigaddset() as macros, so they take no "::".
        sigemptyset(&ignore.sa_mask);
        ::sigaction(SIGINT, &ignore, &_interrupt);
        ::sigaction(SIGQUIT, &ignore, &_quit);
        // NOLINTEND(misc-include-cleaner)
    }

    TerminalSignalsIgnored(const TerminalSignalsIgnored&) = delete;
    TerminalSignalsIgnored& operator=(const TerminalSignalsIgnored&) = delete;
    TerminalSignalsIgnored(TerminalSignalsIgnored&&) = delete;
    TerminalSignalsIgnored& operator=(TerminalSignalsIgnored&&) = delete;

    ~TerminalSignalsIgnored()
    {
        // NOLINTBEGIN(misc-include-cleaner) - sigaction(), SIGINT and SIGQUIT are provided by <signal.h>
        ::sigaction(SIGINT, &_interrupt, nullptr);
        ::sigaction(SIGQUIT, &_quit, nullptr);
        // NOLINTEND(misc-include-cleaner)
    }

    /**
     * The signals the program takes with their default action: those the
     * caller did not already ignore, as a shell leaves a background job's
     * ignored signals ignored.
     */
    [[nodiscard]] sigset_t defaultsForTheProgram() const  // NOLINT(misc-include-cleaner) - sigset_t is provided by <signal.h>
    {
        // NOLINTBEGIN(misc-include-cleaner) - sigset_t, SIG_IGN, SIGINT and SIGQUIT are provided by <signal.h>
        sigset_t defaults;
        sigemptyset(&defaults);
        if (_interrupt.sa_handler != SIG_IGN) {
            sigaddset(&defaults, SIGINT);
        }
        if (_quit.sa_handler != SIG_IGN) {
            sigaddset(&defaults, SIGQUIT);
        }
        // NOLINTEND(misc-include-cleaner)
        return defaults;
    }

private:
    struct sigaction _interrupt { };
    struct sigaction _quit { };
};

/**
 * Read @p descriptor until the other end is closed, @p limit bytes have been
 * read, or @p deadline passes, adding what is read to @p log when given.
 *
 * @return Which of those stopped the read, or the error that stopped it
 *         otherwise: what came back until then is part of what the program
 *         wrote, not all of it.
 */
std::expected<ReadStop, std::error_code> readOutput(int descriptor, std::optional<Clock::time_point> deadline, std::optional<std::size_t> limit, std::string& output, std::ostream* log)
{
    std::array<char, ReadChunkBytes> buffer{};
    while ((! limit.has_value()) || (output.size() < *limit)) {
        int waitMs = -1;
        if (deadline.has_value()) {
            const auto remaining = *deadline - Clock::now();
            if (remaining <= Clock::duration::zero()) {
                return ReadStop::Deadline;
            }
            // NOLINTNEXTLINE(misc-include-cleaner) - std::chrono::ceil is provided by <chrono>
            waitMs = static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(remaining).count());
        }

        // NOLINTNEXTLINE(misc-include-cleaner) - struct pollfd is provided by <poll.h>
        struct pollfd ready { };
        ready.fd = descriptor;
        ready.events = POLLIN;  // NOLINT(misc-include-cleaner) - POLLIN is provided by <poll.h>
        // NOLINTNEXTLINE(misc-include-cleaner) - poll() is provided by <poll.h>
        const int polled = ::poll(&ready, 1, waitMs);
        if (polled == 0) {
            return ReadStop::Deadline;
        }
        if (polled < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected(lastError());
        }

        const ssize_t count = ::read(descriptor, buffer.data(), buffer.size());
        if (count > 0) {
            const std::size_t wanted = limit.has_value() ? std::min(static_cast<std::size_t>(count), *limit - output.size()) : static_cast<std::size_t>(count);
            output.append(buffer.data(), wanted);
            if ((log != nullptr) && (! log->write(buffer.data(), static_cast<std::streamsize>(wanted)).flush())) {
                return std::unexpected(std::make_error_code(std::errc::io_error));
            }
            continue;
        }
        if (count == 0) {
            return ReadStop::Closed;
        }
        if ((errno == EINTR) || (errno == EAGAIN)) {
            continue;
        }
        return std::unexpected(lastError());
    }
    return ReadStop::Limit;
}

/**
 * A pipe, whose ends are closed when it goes out of scope.
 */
struct Pipe {
    OwnedDescriptor readEnd;
    OwnedDescriptor writeEnd;
};

/**
 * @p descriptor, or a copy of it numbered past the standard streams when it
 * has the number of one, as it may when the caller was started with that
 * stream closed.
 *
 * Darwin leaves a descriptor that is copied onto its own number marked to
 * close, so the child would lose an end that already has the number of the
 * stream it is for.
 */
std::expected<OwnedDescriptor, std::error_code> pastTheStreams(OwnedDescriptor descriptor)
{
    if (descriptor.get() > STDERR_FILENO) {
        return descriptor;
    }
    OwnedDescriptor copy{ ::fcntl(descriptor.get(), F_DUPFD_CLOEXEC, STDERR_FILENO + 1) };
    if (copy.get() < 0) {
        return std::unexpected(lastError());
    }
    return copy;
}

/**
 * Create a pipe both of whose ends close when a program is started, and
 * neither of which has the number of a standard stream.
 *
 * Where the system creates it in one step, nothing between the two can
 * inherit an end: a program started from elsewhere at that moment would
 * otherwise hold the write end open, and the read below would wait for it
 * rather than for the child.
 */
std::expected<Pipe, std::error_code> openPipe()
{
    std::array<int, 2> ends{ -1, -1 };
#if defined(__APPLE__)
    const int result = ::pipe(ends.data());
#else
    const int result = ::pipe2(ends.data(), O_CLOEXEC);
#endif
    if (result != 0) {
        return std::unexpected(lastError());
    }
    OwnedDescriptor first{ ends[0] };
    OwnedDescriptor second{ ends[1] };
#if defined(__APPLE__)
    if ((! closeOnExec(first.get())) || (! closeOnExec(second.get()))) {
        return std::unexpected(lastError());
    }
#endif
    auto readEnd = pastTheStreams(std::move(first));
    if (! readEnd.has_value()) {
        return std::unexpected(readEnd.error());
    }
    auto writeEnd = pastTheStreams(std::move(second));
    if (! writeEnd.has_value()) {
        return std::unexpected(writeEnd.error());
    }
    return Pipe{ .readEnd = std::move(*readEnd), .writeEnd = std::move(*writeEnd) };
}

/**
 * The name of @p variable, which is NAME=value or a name alone.
 */
std::string_view nameOf(const std::string_view variable)
{
    return variable.substr(0, variable.find('='));
}

/**
 * The environment of this process with @p changes made, each variable as
 * NAME=value.
 */
std::vector<std::string> environmentWith(const EnvironmentChanges& changes)
{
    std::vector<std::string> variables = changes.given;
    if (environ != nullptr) {
        const auto isReplaced = [&](const std::string_view variable) {
            const auto isSameName = [name = nameOf(variable)](const std::string_view other) {
                return nameOf(other) == name;
            };
            return std::ranges::any_of(changes.withheld, isSameName) || std::ranges::any_of(changes.given, isSameName);
        };
        const auto isEntry = [](const char* entry) {
            return entry != nullptr;
        };
        const std::ranges::subrange entries{ environ, std::unreachable_sentinel };
        std::ranges::remove_copy_if(entries | std::views::take_while(isEntry), std::back_inserter(variables), isReplaced);
    }
    return variables;
}

/**
 * @p strings as posix_spawn takes them: a pointer to each, then a null one.
 */
std::vector<char*> pointersTo(const std::vector<std::string>& strings)
{
    std::vector<char*> pointers;
    pointers.reserve(strings.size() + 1);
    for (const std::string& string : strings) {
        // posix_spawn takes char* const[] for historical reasons and does not
        // write through it.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        pointers.push_back(const_cast<char*>(string.c_str()));
    }
    pointers.push_back(nullptr);
    return pointers;
}

/**
 * Start the program @p arguments name with the environment @p variables, set
 * up as the two functions record it.
 *
 * @return The child's process id, or the error that kept it from starting.
 */
std::expected<pid_t, std::error_code> spawn(const std::vector<std::string>& arguments,  // NOLINT(misc-include-cleaner) - pid_t is provided by <sys/types.h>
                                            const std::vector<std::string>& variables,
                                            const std::function<int(posix_spawn_file_actions_t&)>& recordActionsIn,
                                            const std::function<int(posix_spawnattr_t&)>& recordAttributesIn)
{
    const std::vector<char*> argv = pointersTo(arguments);
    const std::vector<char*> environment = pointersTo(variables);

    posix_spawn_file_actions_t actions;
    if (const int result = ::posix_spawn_file_actions_init(&actions); result != 0) {
        return std::unexpected(std::error_code{ result, std::generic_category() });
    }
    posix_spawnattr_t attributes;
    if (const int result = ::posix_spawnattr_init(&attributes); result != 0) {
        ::posix_spawn_file_actions_destroy(&actions);
        return std::unexpected(std::error_code{ result, std::generic_category() });
    }
    pid_t child = -1;
    int result = recordActionsIn(actions);
    if (result == 0) {
        result = recordAttributesIn(attributes);
    }
    if (result == 0) {
        result = ::posix_spawn(&child, argv.front(), &actions, &attributes, argv.data(), environment.data());
    }
    ::posix_spawnattr_destroy(&attributes);
    ::posix_spawn_file_actions_destroy(&actions);
    if (result != 0) {
        return std::unexpected(std::error_code{ result, std::generic_category() });
    }
    return child;
}

/**
 * Wait for @p child to end, however long it takes.
 *
 * @return What waitpid returned: the child's id once it has been waited for.
 */
pid_t waitUntilEnded(pid_t child, int& status)
{
    pid_t waited = ::waitpid(child, &status, 0);
    while ((waited < 0) && (errno == EINTR)) {
        waited = ::waitpid(child, &status, 0);
    }
    return waited;
}

/**
 * A process group nothing is left running in once it goes, or once this
 * process ends, however it ends.
 *
 * The group is led by a shell that waits on a pipe this process holds the
 * other end of. The system closes the pipe when this process ends, and the
 * leader then kills the group.
 */
class ProgramGroup {
public:
    ProgramGroup(pid_t leader, OwnedDescriptor lifeline)
        : _leader(leader)
        , _lifeline(std::move(lifeline))
    {
    }

    ProgramGroup(const ProgramGroup&) = delete;
    ProgramGroup& operator=(const ProgramGroup&) = delete;
    ProgramGroup(ProgramGroup&&) = delete;
    ProgramGroup& operator=(ProgramGroup&&) = delete;

    ~ProgramGroup()
    {
        stop();
        int status = 0;
        waitUntilEnded(_leader, status);
    }

    [[nodiscard]] pid_t id() const
    {
        return _leader;
    }

    /**
     * Kill every process in the group. The leader is not waited for while
     * the group lives, so its id cannot have been reused.
     */
    void stop() const
    {
        ::killpg(_leader, SIGKILL);  // NOLINT(misc-include-cleaner) - killpg() and SIGKILL are provided by <signal.h>
    }

private:
    pid_t _leader;
    OwnedDescriptor _lifeline;
};

/**
 * A program that has started, in a group of its own or in the caller's.
 */
class StartedProgram {
public:
    /**
     * @param group The group the program runs in, or null when it runs in the
     *        caller's.
     */
    StartedProgram(pid_t id, const ProgramGroup* group)
        : _id(id)
        , _group(group)
    {
    }

    [[nodiscard]] pid_t id() const
    {
        return _id;
    }

    /**
     * Kill the program, with everything in its group when it has one of its
     * own. A program that left that group is killed too, with the group it
     * leads. The program is not yet waited for, so its id cannot have been
     * reused.
     */
    void stop() const
    {
        // NOLINTBEGIN(misc-include-cleaner) - killpg(), kill() and SIGKILL are provided by <signal.h>
        if (_group != nullptr) {
            _group->stop();
            ::killpg(_id, SIGKILL);
        }
        ::kill(_id, SIGKILL);
        // NOLINTEND(misc-include-cleaner)
    }

private:
    pid_t _id;
    const ProgramGroup* _group;
};

/**
 * Describe to posix_spawn the streams of a group's leader, which reads
 * @p lifeline and writes nowhere.
 *
 * @return 0, or the error of the first action that could not be recorded.
 */
int recordLeaderStreams(posix_spawn_file_actions_t& actions, int lifeline)
{
    if (const int result = ::posix_spawn_file_actions_adddup2(&actions, lifeline, STDIN_FILENO); result != 0) {
        return result;
    }
    if (const int result = ::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0); result != 0) {
        return result;
    }
    return ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
}

/**
 * Describe to posix_spawn a group's leader: it leads a new group, and every
 * signal is blocked in it, so one a program sends to the whole group does not
 * end the leader before this process ends.
 *
 * @return 0, or the error of the first attribute that could not be recorded.
 */
int recordLeaderAttributes(posix_spawnattr_t& attributes)
{
    // NOLINTNEXTLINE(hicpp-signed-bitwise) - POSIX spawn flag API
    if (const int result = ::posix_spawnattr_setflags(&attributes, static_cast<short>(POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK)); result != 0) {
        return result;
    }
    if (const int result = ::posix_spawnattr_setpgroup(&attributes, 0); result != 0) {
        return result;
    }
    sigset_t blocked;  // NOLINT(misc-include-cleaner) - sigset_t is provided by <signal.h>
    // Darwin defines sigfillset() as a macro, so it takes no "::".
    sigfillset(&blocked);  // NOLINT(misc-include-cleaner) - sigfillset() is provided by <signal.h>
    return ::posix_spawnattr_setsigmask(&attributes, &blocked);
}

/**
 * Start a group with only its leader in it.
 */
std::expected<std::unique_ptr<ProgramGroup>, std::error_code> startGroup()
{
    auto lifeline = openPipe();
    if (! lifeline.has_value()) {
        return std::unexpected(lifeline.error());
    }
    const auto leader = spawn(
        { "/bin/sh", "-c", "read -r line; kill -KILL 0" },
        {},
        [&](posix_spawn_file_actions_t& actions) {
        return recordLeaderStreams(actions, lifeline->readEnd.get());
    },
        recordLeaderAttributes);
    if (! leader.has_value()) {
        return std::unexpected(leader.error());
    }
    return std::make_unique<ProgramGroup>(*leader, std::move(lifeline->writeEnd));
}

/**
 * Start the program @p arguments name in @p group, or in the caller's when
 * null, with its output sent to @p writeEnd and @p defaults reset to their
 * default action, when given.
 *
 * @return The child's process id, or the error that kept it from starting.
 */
std::expected<pid_t, std::error_code> startProgram(const std::vector<std::string>& arguments,
                                                   int writeEnd,
                                                   const RunOptions& options,
                                                   const ProgramGroup* group,
                                                   const sigset_t* defaults)  // NOLINT(misc-include-cleaner) - sigset_t is provided by <signal.h>
{
    return spawn(
        arguments,
        environmentWith(options.environment),
        [&](posix_spawn_file_actions_t& actions) {
        return recordActions(actions, writeEnd, options.capture, options.workingDirectory);
    },
        [&](posix_spawnattr_t& attributes) {
        return recordAttributes(attributes, group != nullptr ? std::optional{ group->id() } : std::nullopt, defaults);
    });
}

/**
 * Wait for @p program to end until @p deadline passes, then kill it and wait
 * for that. Closed output alone does not mean it has exited, so one that
 * exits soon after closing it is still waited for until the deadline.
 *
 * @return What waitpid returned: the program's id once it has been waited for.
 */
pid_t waitUntilDeadline(const StartedProgram& program, Clock::time_point deadline, int& status, bool& timedOut)
{
    while (true) {
        // NOLINTNEXTLINE(misc-include-cleaner) - WNOHANG is provided by <sys/wait.h>
        const pid_t waited = ::waitpid(program.id(), &status, WNOHANG);
        if ((waited < 0) && (errno == EINTR)) {
            continue;
        }
        if (waited != 0) {
            return waited;
        }
        if (Clock::now() >= deadline) {
            program.stop();
            timedOut = true;
            return waitUntilEnded(program.id(), status);
        }
        ::poll(nullptr, 0, ReapPollIntervalMs);
    }
}

/**
 * Wait for @p program to end and record in @p completion how it did.
 *
 * With a @p deadline, a program still running when it passes is killed. A
 * program stopped for its time is reported as such alone, however it ended.
 */
std::expected<void, std::error_code> waitFor(const StartedProgram& program, std::optional<Clock::time_point> deadline, Completion& completion)
{
    int status = 0;
    const pid_t waited = deadline.has_value() ? waitUntilDeadline(program, *deadline, status, completion.timedOut)
                                              : waitUntilEnded(program.id(), status);
    if (waited != program.id()) {
        return std::unexpected(lastError());
    }
    if (completion.timedOut) {
        return {};
    }

    // NOLINTBEGIN(misc-include-cleaner) - the wait status macros are provided by <sys/wait.h>
    if (WIFEXITED(status)) {
        completion.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        completion.signal = WTERMSIG(status);
    }
    // NOLINTEND(misc-include-cleaner)
    return {};
}

/**
 * The log of @p options, to add to, or nothing when they name none.
 */
std::expected<std::optional<std::ofstream>, std::error_code> openLog(const RunOptions& options)
{
    if (! options.log.has_value()) {
        return std::nullopt;
    }
    std::ofstream log{ *options.log, std::ios::binary | std::ios::app };
    if (! log) {
        return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    return log;
}

/**
 * Read what @p program writes to @p readEnd, adding it to @p log when given,
 * and wait for it to end, as @p options say.
 */
std::expected<Completion, std::error_code> followToItsEnd(const StartedProgram& program, OwnedDescriptor& readEnd, const RunOptions& options, std::ofstream* log)
{
    std::optional<Clock::time_point> deadline;
    if (options.timeout.has_value()) {
        deadline = Clock::now() + *options.timeout;
    }

    Completion completion;
    const auto read = readOutput(readEnd.get(), deadline, options.outputLimit, completion.output, log);
    readEnd.close();

    // Output still open at the deadline means the child, or something it
    // started, is still running even when the child itself has exited.
    if (read.has_value() && (*read == ReadStop::Deadline)) {
        program.stop();
        completion.timedOut = true;
        deadline.reset();
    }

    // The child is waited for whichever way the read ended, so no program is
    // left behind, and a read that stopped early is reported rather than
    // passed off as everything the program wrote.
    const auto waited = waitFor(program, deadline, completion);
    if (! read.has_value()) {
        return std::unexpected(read.error());
    }
    if (! waited.has_value()) {
        return std::unexpected(waited.error());
    }
    return completion;
}

}  // anonymous namespace

std::expected<Completion, std::error_code> runProgram(const std::vector<std::string>& arguments, const RunOptions& options)
{
    if (arguments.empty()) {
        return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
    // A program outside the terminal's foreground group would stop at its
    // first read from the terminal, and the caller would wait for it forever.
    if ((options.capture == OutputCapture::Terminal) && (options.group == ProcessGroup::Own)) {
        return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }

    auto log = openLog(options);
    if (! log.has_value()) {
        return std::unexpected(log.error());
    }

#if defined(__APPLE__)
    std::unique_lock starting{ startingPrograms() };
#endif
    std::unique_ptr<const ProgramGroup> group;
    if (options.group == ProcessGroup::Own) {
        auto started = startGroup();
        if (! started.has_value()) {
            return std::unexpected(started.error());
        }
        group = std::move(*started);
    }

    auto output = openPipe();
    if (! output.has_value()) {
        return std::unexpected(output.error());
    }

    // Ignored from before the child starts until it has been waited for, so
    // an interrupt from the terminal stops the program and leaves the caller
    // to report how it ended.
    std::optional<TerminalSignalsIgnored> ignored;
    std::optional<sigset_t> defaults;  // NOLINT(misc-include-cleaner) - sigset_t is provided by <signal.h>
    if (options.capture == OutputCapture::Terminal) {
        // What the caller wrote before goes out ahead of what the program writes.
        // A stream that cannot be written out has nothing the program could follow.
        std::ignore = std::fflush(nullptr);
        ignored.emplace();
        defaults = ignored->defaultsForTheProgram();
    }

    const auto child = startProgram(arguments, output->writeEnd.get(), options, group.get(), defaults.has_value() ? &*defaults : nullptr);
#if defined(__APPLE__)
    starting.unlock();
#endif
    // The parent's copy is closed so the read below ends once the child and
    // anything it started have closed theirs.
    output->writeEnd.close();
    if (! child.has_value()) {
        return std::unexpected(child.error());
    }
    if (options.onStarted) {
        options.onStarted();
    }

    return followToItsEnd(StartedProgram{ *child, group.get() }, output->readEnd, options, log->has_value() ? &**log : nullptr);
}

}  // namespace scrap::Process
