#include "command/WarningKeepingRunner.h"

#include "build/BuildStep.h"
#include "build/StepRunner.h"
#include "command/DependencyWarnings.h"
#include "file/WholeFile.h"

#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * The file that holds what the compiler warned of in the source of @p step.
 */
std::filesystem::path warningsFileOf(const Build::BuildStep& step)
{
    std::filesystem::path file = step.directory / step.output;
    file += ".warnings";
    return file;
}

}  // anonymous namespace

WarningKeepingRunner::WarningKeepingRunner(Build::StepRunner& runner)
    : _runner(&runner)
{
}

Build::StepResult WarningKeepingRunner::run(const Build::BuildStep& step)
{
    Build::StepResult result = _runner->run(step);
    if (! step.fetchedDependency.has_value()) {
        return result;
    }
    {
        const std::scoped_lock lock{ _mutex };
        _compiledDependencies.insert(*step.fetchedDependency);
    }
    BuildWarnings warnings;
    if (! result.failure.has_value()) {
        takeWarnings(warnings, result.output);
    }
    if ((! keepWarnings(warningsFileOf(step), warnings)) && (warnings.count > 0)) {
        result.output.clear();
    }
    return result;
}

const std::set<std::string>& WarningKeepingRunner::compiledDependencies() const
{
    return _compiledDependencies;
}

BuildWarnings keptWarnings(const std::vector<Build::BuildStep>& steps, const std::string_view dependency)
{
    BuildWarnings warnings;
    for (const Build::BuildStep& step : steps) {
        if (step.fetchedDependency != dependency) {
            continue;
        }
        // Most sources have no such file, as their compiler did not warn.
        if (const auto kept = File::readWholeFile(warningsFileOf(step)); kept.has_value()) {
            takeWarnings(warnings, *kept);
        }
    }
    return warnings;
}

}  // namespace scrap::Command
