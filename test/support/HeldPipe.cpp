#include "support/HeldPipe.h"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <unistd.h>

namespace scrap::TestSupport {

namespace {

constexpr int EndWaitMs = 10000;

}  // namespace

HeldPipe::HeldPipe()
{
    // Both ends stay open across exec, so a started program inherits them.
    if (::pipe(_ends.data()) != 0) {
        ADD_FAILURE() << "cannot make a pipe: " << std::strerror(errno);
    }
}

HeldPipe::~HeldPipe()
{
    releaseWriteEnd();
    if (_ends[0] >= 0) {
        ::close(_ends[0]);
    }
}

void HeldPipe::releaseWriteEnd()
{
    if (_ends[1] >= 0) {
        ::close(_ends[1]);
        _ends[1] = -1;
    }
}

bool HeldPipe::comesToItsEnd() const
{
    pollfd ready{ .fd = _ends[0], .events = POLLIN, .revents = 0 };
    if (::poll(&ready, 1, EndWaitMs) != 1) {
        return false;
    }
    char byte = 0;
    return ::read(_ends[0], &byte, 1) == 0;
}

}  // namespace scrap::TestSupport
