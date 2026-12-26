#pragma once

#include "build/BuildReporter.h"
#include "build/BuildStep.h"
#include "compile/BuildProfile.h"

#include <filesystem>
#include <iosfwd>
#include <string>
#include <string_view>

namespace scrap::Command {

/**
 * @brief Writes what a build is doing, a line per step.
 *
 * Each line names what the step is about, in the form the other commands
 * report their progress in:
 *
 *     Compiling hello (src/main.cpp)
 *       Linking hello (build/debug/bin/hello)
 *
 * What the compiler wrote is written once its step has ended; with steps
 * running at once, other lines may come between the two. The compiler is
 * asked for colour, since a build usually runs in a terminal; where the
 * output is not a terminal the colour is taken back out, so a log holds the
 * diagnostics and not the sequences that colour them. Whatever else a
 * diagnostic carries reaches the terminal as text, never as instructions.
 */
class StreamBuildReporter final : public Build::BuildReporter {
public:
    /**
     * @param out Where the progress and the compiler's output go.
     * @param keepColor Whether to leave the colour the compiler wrote.
     */
    StreamBuildReporter(std::ostream& out, bool keepColor);

    void started(const Build::BuildStep& step) override;
    void finished(const Build::BuildStep& step, std::string_view output) override;

private:
    std::ostream* _out;
    bool _keepColor;
};

/**
 * @brief The line written before waiting for another command that uses
 *        @p directory, a build directory relative to the project root.
 */
[[nodiscard]] std::string renderWaitingForBuild(const std::filesystem::path& directory);

/**
 * @brief The line that ends a build of @p profile that succeeded.
 */
[[nodiscard]] std::string renderBuildFinished(Compile::BuildProfile profile);

/**
 * @brief The line written before an executable that was built is started.
 *
 * @param target The executable target.
 * @param executable Where it was written, relative to the project root.
 */
[[nodiscard]] std::string renderRunning(std::string_view target, const std::filesystem::path& executable);

}  // namespace scrap::Command
