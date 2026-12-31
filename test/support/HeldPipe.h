#pragma once

#include <array>

namespace scrap::TestSupport {

/**
 * @brief A pipe that the programs started while it lives inherit, which tells
 * when every one that inherited it is gone.
 *
 * Reports a test failure if the pipe cannot be made, so a broken fixture is
 * not mistaken for a failure of the code under test.
 */
class HeldPipe {
public:
    HeldPipe();

    HeldPipe(const HeldPipe&) = delete;
    HeldPipe& operator=(const HeldPipe&) = delete;
    HeldPipe(HeldPipe&&) = delete;
    HeldPipe& operator=(HeldPipe&&) = delete;

    ~HeldPipe();

    /**
     * @brief Close this process's write end, which leaves the write end to
     * those that inherited it.
     */
    void releaseWriteEnd();

    /**
     * @brief Whether the read end reaches its end, which it does once every
     * holder of the write end is gone.
     *
     * Waits up to 10 seconds. The bound only keeps a failure from hanging the
     * test.
     */
    [[nodiscard]] bool comesToItsEnd() const;

private:
    std::array<int, 2> _ends{ -1, -1 };
};

}  // namespace scrap::TestSupport
