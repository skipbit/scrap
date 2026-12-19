#include "build/StepRunner.h"

#include "build/BuildStep.h"
#include "process/Subprocess.h"

#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

namespace scrap::Build {

namespace {

/**
 * How the environment of @p step differs from that of scrap. LANGUAGE has a
 * compiler write its messages in English and leaves the encoding as it is.
 */
Process::EnvironmentChanges environmentFor(const BuildStep& step)
{
    Process::EnvironmentChanges changes;
    if (step.fetchedDependency.has_value()) {
        changes.given.emplace_back("LANGUAGE=C");
    }
    return changes;
}

}  // anonymous namespace

StepRunner::~StepRunner() = default;

StepResult ProgramStepRunner::run(const BuildStep& step)
{
    const std::filesystem::path outputDirectory = (step.directory / step.output).parent_path();
    std::error_code ec;
    std::filesystem::create_directories(outputDirectory, ec);
    if (ec) {
        return StepResult{
            .output = {},
            .failure = StepFailure{ .kind = StepFailureKind::CannotCreateDirectory, .path = outputDirectory, .code = ec, .status = 0 }
        };
    }
    // An archiver adds to a library already there, so one left by an earlier
    // build would keep the objects of sources since removed. Should removing
    // it fail, the archiver cannot write there either and reports why.
    if (step.kind == StepKind::Archive) {
        std::filesystem::remove(step.directory / step.output, ec);
    }

    auto completion = Process::runProgram(step.arguments, { .workingDirectory = step.directory, .capture = Process::OutputCapture::Combined, .group = Process::ProcessGroup::Caller, .timeout = std::nullopt, .outputLimit = std::nullopt, .environment = environmentFor(step) });
    if (! completion.has_value()) {
        const std::filesystem::path failedPath = step.arguments.empty() ? std::filesystem::path{} : std::filesystem::path{ step.arguments.front() };
        return StepResult{
            .output = {},
            .failure = StepFailure{ .kind = StepFailureKind::CannotStart, .path = failedPath, .code = completion.error(), .status = 0 }
        };
    }

    StepResult result{ .output = std::move(completion->output), .failure = std::nullopt };
    if (const std::optional<int> signal = completion->signal; signal.has_value()) {
        result.failure = StepFailure{ .kind = StepFailureKind::Signalled, .path = {}, .code = {}, .status = *signal };
    } else if (completion->exitCode != 0) {
        result.failure = StepFailure{ .kind = StepFailureKind::Exited, .path = {}, .code = {}, .status = completion->exitCode.value_or(-1) };
    }
    return result;
}

}  // namespace scrap::Build
