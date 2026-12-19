#pragma once

#include "build/BuildStep.h"
#include "build/StepRunner.h"
#include "command/DependencyWarnings.h"

#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Command {

/**
 * @brief Carries out steps with another runner, and keeps what a compiler
 *        warned of in a source of a fetched dependency beside the object.
 *
 * The project cannot correct such a warning, so the result of the step no
 * longer holds it. It is kept for each source, since a build compiles only
 * those that changed, and before the step is known to have succeeded, so a
 * build that stops anywhere loses none. What the compiler wrote stays in the
 * result when the source failed, and when it cannot be kept.
 */
class WarningKeepingRunner final : public Build::StepRunner {
public:
    /**
     * @param runner What carries out the steps, which outlives this.
     */
    explicit WarningKeepingRunner(Build::StepRunner& runner);

    [[nodiscard]] Build::StepResult run(const Build::BuildStep& step) override;

    /**
     * @brief The fetched dependencies a source was compiled of, once every
     *        step has ended.
     */
    [[nodiscard]] const std::set<std::string>& compiledDependencies() const;

private:
    Build::StepRunner* _runner;
    std::mutex _mutex;  ///< Held to change the dependencies, as steps run at once.
    std::set<std::string> _compiledDependencies;
};

/**
 * @brief What is kept of the sources of @p dependency that @p steps compile,
 *        by this build and by earlier ones.
 */
[[nodiscard]] BuildWarnings keptWarnings(const std::vector<Build::BuildStep>& steps, std::string_view dependency);

}  // namespace scrap::Command
