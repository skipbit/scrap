#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace scrap::Process {

/**
 * @brief Which of a program's output streams are read back.
 */
enum class OutputCapture : std::uint8_t {
    StandardOutput,  ///< Standard output is read; standard error is discarded.
    Combined,        ///< Both streams are read together, in the order written.
    Terminal         ///< Nothing is read: the program shares the caller's standard input, output and error.
};

/**
 * @brief Which process group a program runs in.
 */
enum class ProcessGroup : std::uint8_t {
    Caller,  ///< The caller's, so an interrupt from the terminal reaches it as well.
    Own      ///< One of its own, in which nothing outlives the run or the caller.
};

/**
 * @brief How the environment of a program differs from the caller's.
 */
struct EnvironmentChanges {
    std::vector<std::string> withheld;  ///< Names of the variables the program does not inherit.
    std::vector<std::string> given;     ///< Variables set for the program, each as NAME=value, in place of inherited ones.
};

/**
 * @brief How a program is run and how long it is waited for.
 */
struct RunOptions {
    std::filesystem::path workingDirectory;                 ///< Where it runs, or empty to run it where the caller runs.
    OutputCapture capture = OutputCapture::StandardOutput;  ///< Which output streams are read back.
    ProcessGroup group = ProcessGroup::Caller;              ///< Which process group it runs in.
    std::optional<std::chrono::milliseconds> timeout;       ///< How long it may run, or none to wait until it ends.
    std::optional<std::size_t> outputLimit;                 ///< Most bytes read back, or none to read everything.
    EnvironmentChanges environment;                         ///< What it does not inherit from the caller's environment as it is.
    /// The file what is read is also added to as it arrives, so it outlives a
    /// caller that is stopped, or none to only read it back.
    std::optional<std::filesystem::path> log = std::nullopt;
    /// Called once the program has started, before it is waited for; a file
    /// it was started from may be removed from then on.
    std::function<void()> onStarted = nullptr;
};

/**
 * @brief How a program that ran came to an end, and what it wrote.
 *
 * Exactly one of exitCode, signal and timedOut is set: a program whose time
 * ran out is reported as such, even when it exited on its own.
 */
struct Completion {
    std::optional<int> exitCode;  ///< Set when the program exited and its time did not run out.
    std::optional<int> signal;    ///< Set when a signal stopped the program and its time did not run out.
    bool timedOut = false;        ///< Set when the time ran out before the program ended and closed its output.
    std::string output;           ///< What the program wrote to the streams read back.
};

/**
 * @brief Run a program to completion and read back its output.
 *
 * The program is started directly, without a shell, so each argument reaches
 * it as written. It inherits the environment but for the changes asked for,
 * and reads nothing from standard input, unless its output capture is
 * Terminal.
 *
 * With Terminal the program takes the caller's place at the terminal: what
 * the caller's C streams hold is written out first, the program shares the
 * caller's three streams, and an interrupt or a quit from the terminal
 * reaches it with the default action while the caller ignores both until the
 * program ends. A signal the caller was started with ignored stays ignored in
 * the program, as it does for a shell's background job. Terminal runs in the
 * caller's process group; with ProcessGroup::Own it is refused.
 *
 * Several programs may be run at once from several threads. A Terminal run
 * changes how the whole process takes the terminal's signals, so it runs
 * alone.
 *
 * When a timeout is given and it passes while the program is still running,
 * or while its output is still open, the program is killed, together with its
 * process group when it has one of its own, and with the group it leads when
 * it has moved to another. Output past the limit is not read, so a program
 * that keeps writing sees its output closed.
 *
 * In a group of its own, everything the program started is killed once the
 * run is over, and the program with it as soon as the caller ends, even when
 * a signal kills the caller. What has moved to another process group by then
 * is not reached.
 *
 * @param arguments The command line; the first is the path of the program.
 * @param options How the program is run.
 * @return How the program ended, or why it could not be started or read:
 *   invalid_argument for an empty command line, or for Terminal with
 *   ProcessGroup::Own, and io_error when the log cannot be written.
 */
[[nodiscard]] std::expected<Completion, std::error_code> runProgram(const std::vector<std::string>& arguments, const RunOptions& options);

}  // namespace scrap::Process
