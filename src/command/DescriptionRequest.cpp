#include "command/DescriptionRequest.h"

#include "command/CommandEntry.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <future>
#include <span>
#include <string>
#include <vector>

namespace scrap::Command {

namespace {

constexpr std::size_t AskedPerProcessor = 2;
constexpr std::size_t MostAskedAtOnce = 16;

}  // namespace

std::size_t sourcesAskedAtOnce(unsigned processors)
{
    return std::min(processors * AskedPerProcessor, MostAskedAtOnce);
}

std::vector<std::string> askDescriptions(std::span<const CommandEntry::DescriptionSource> sources, std::size_t mostAtOnce)
{
    std::vector<std::string> descriptions(sources.size());
    std::atomic<std::size_t> next = 0;
    const auto askTheRest = [&] {
        for (std::size_t index = next++; index < sources.size(); index = next++) {
            descriptions[index] = sources[index]();
        }
    };

    // Declared after what the workers use: destroying a future from std::async
    // waits for its worker, so an exception leaves none running.
    std::vector<std::future<void>> workers;
    const std::size_t count = std::min(sources.size(), mostAtOnce);
    workers.reserve(count);
    // Allowing std::launch::deferred leaves the work to this thread when the
    // system starts no other.
    for (std::size_t started = 0; started < count; ++started) {
        workers.push_back(std::async(std::launch::async | std::launch::deferred, askTheRest));
    }
    for (std::future<void>& worker : workers) {
        worker.get();
    }
    return descriptions;
}

}  // namespace scrap::Command
