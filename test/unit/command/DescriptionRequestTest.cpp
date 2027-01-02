#include "command/DescriptionRequest.h"

#include "command/CommandEntry.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

using namespace scrap::Command;

namespace {

constexpr std::chrono::seconds LongestWait{ 5 };

/// How long one source too many is given to join the others.
constexpr std::chrono::milliseconds TimeToJoin{ 50 };

/**
 * Counts the sources running at the same time, and lets each wait until a
 * number of them have been.
 */
class Gathering {
public:
    /**
     * Join the sources running, wait until @p expected of them have been at
     * the same time, and leave after a while. Once one has waited in vain,
     * none waits.
     *
     * @return Whether that many were before the longest wait passed.
     */
    bool meet(std::size_t expected)
    {
        std::unique_lock lock{ _mutex };
        ++_present;
        _most = std::max(_most, _present);
        _changed.notify_all();
        const bool met = _changed.wait_for(lock, LongestWait, [&] {
            return _gaveUp || (_most >= expected);
        }) && (! _gaveUp);
        _gaveUp = ! met;
        _changed.wait_for(lock, TimeToJoin, [&] {
            return _gaveUp || (_most > expected);
        });
        --_present;
        return met;
    }

    std::size_t most() const
    {
        const std::scoped_lock lock{ _mutex };
        return _most;
    }

private:
    mutable std::mutex _mutex;
    std::condition_variable _changed;
    std::size_t _present = 0;
    std::size_t _most = 0;
    bool _gaveUp = false;
};

}  // namespace

TEST(DescriptionRequestTest, AsksTwoForEachProcessorAndNoMoreThanSixteen)
{
    EXPECT_EQ(sourcesAskedAtOnce(1), 2U);
    EXPECT_EQ(sourcesAskedAtOnce(2), 4U);
    EXPECT_EQ(sourcesAskedAtOnce(8), 16U);
    EXPECT_EQ(sourcesAskedAtOnce(9), 16U);
}

TEST(DescriptionRequestTest, NoSourceGivesNoDescription)
{
    EXPECT_TRUE(askDescriptions({}, 1).empty());
}

TEST(DescriptionRequestTest, AsksAsManyAsAllowedAtTheSameTimeAndNoMore)
{
    constexpr std::size_t Allowed = 3;
    Gathering gathering;
    const std::vector<CommandEntry::DescriptionSource> sources((Allowed * 2) + 1, [&] {
        return gathering.meet(Allowed) ? "met" : "alone";
    });

    const std::vector<std::string> descriptions = askDescriptions(sources, Allowed);

    EXPECT_EQ(descriptions, std::vector<std::string>(sources.size(), "met"));
    EXPECT_EQ(gathering.most(), Allowed);
}

TEST(DescriptionRequestTest, KeepsTheOrderWhicheverAnswersFirst)
{
    Gathering gathering;
    const std::vector<CommandEntry::DescriptionSource> sources{
        [&] {
        return gathering.meet(2) ? "first" : "alone";
    },
        [&] {
        return gathering.meet(2) ? "second" : "alone";
    },
        [] {
        return "third";
    },
    };

    EXPECT_EQ(askDescriptions(sources, 2), (std::vector<std::string>{ "first", "second", "third" }));
}

TEST(DescriptionRequestTest, PassesOnWhatASourceThrowsOnceTheOthersHaveEnded)
{
    Gathering gathering;
    std::atomic<bool> ended = false;
    const std::vector<CommandEntry::DescriptionSource> sources{
        [&]() -> std::string {
        gathering.meet(2);
        throw std::runtime_error{ "no description" };
    },
        [&] {
        gathering.meet(2);
        ended = true;
        return "second";
    },
    };

    EXPECT_THROW((void)askDescriptions(sources, 2), std::runtime_error);
    EXPECT_TRUE(ended);
}
