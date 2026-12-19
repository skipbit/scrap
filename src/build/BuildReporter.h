#pragma once

#include "build/BuildStep.h"

namespace scrap::Build {

/**
 * @brief Told of each step as the build runs it.
 *
 * Calls come one at a time, from whichever thread ran the step.
 */
class BuildReporter {
public:
    virtual ~BuildReporter();
    BuildReporter(const BuildReporter&) = default;
    BuildReporter& operator=(const BuildReporter&) = default;
    BuildReporter(BuildReporter&&) = default;
    BuildReporter& operator=(BuildReporter&&) = default;

    /**
     * @brief @p step is about to run.
     */
    virtual void started(const BuildStep& step) = 0;

    /**
     * @brief @p step has ended, whether or not it succeeded.
     *
     * @param step The step that ran.
     * @param result What it came to, with what its program wrote.
     */
    virtual void finished(const BuildStep& step, const StepResult& result) = 0;

protected:
    BuildReporter() = default;
};

}  // namespace scrap::Build
