#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace scrap::Build {

/**
 * @brief What a step of the build does, listed in the order the kinds run in.
 */
enum class StepKind : std::uint8_t {
    Compile,
    Archive,
    Link
};

/// The number of kinds. Link is the last kind listed.
inline constexpr std::size_t StepKindCount = static_cast<std::size_t>(StepKind::Link) + 1;

/**
 * @brief One program the build runs, with what it is said to do.
 */
struct BuildStep {
    StepKind kind = StepKind::Compile;
    std::string target;                         ///< The target the step builds.
    std::filesystem::path subject;              ///< What names the step: the source, or the file it writes.
    std::filesystem::path directory;            ///< Where the program runs, absolute.
    std::filesystem::path output;               ///< The file it writes, relative to the directory.
    std::vector<std::string> arguments;         ///< The command line, starting with the program.
    std::vector<std::filesystem::path> inputs;  ///< The files it reads, relative to the directory: the source, the objects or the libraries.
    /// The directories it names for headers, in the order and the form named:
    /// a header added to one may change what the source includes.
    std::vector<std::filesystem::path> searchedDirectories;
    /// The file the compiler lists every other file the step read in,
    /// relative to the directory, or nothing when it is not asked for one.
    std::optional<std::filesystem::path> dependencyFile;
    /// The name of the dependency whose source it compiles, when that is
    /// fetched. Its compiler writes English, so its warnings can be counted.
    std::optional<std::string> fetchedDependency;
};

/**
 * @brief How a step came to fail.
 */
enum class StepFailureKind : std::uint8_t {
    CannotCreateDirectory,  ///< The directory its output goes in could not be created.
    CannotStart,            ///< The program could not be started.
    Exited,                 ///< The program exited with a status other than 0.
    Signalled               ///< A signal stopped the program.
};

/**
 * @brief Why a step failed.
 */
struct StepFailure {
    StepFailureKind kind = StepFailureKind::Exited;
    std::filesystem::path path;  ///< The directory that could not be created, or the program that could not start.
    std::error_code code;        ///< The system's reason, for the first two kinds.
    int status = 0;              ///< The exit status, or the number of the signal.
};

/**
 * @brief What carrying out a step came to.
 */
struct StepResult {
    std::string output;                  ///< What the program wrote, both streams together.
    std::optional<StepFailure> failure;  ///< Why the step failed, or nothing when it succeeded.
};

/**
 * @brief The step that failed, and why.
 */
struct FailedStep {
    BuildStep step;
    StepFailure failure;
    std::string output;  ///< What the program wrote, both streams together.
};

}  // namespace scrap::Build
