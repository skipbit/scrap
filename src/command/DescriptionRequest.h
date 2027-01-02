#pragma once

#include "command/CommandEntry.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace scrap::Command {

/**
 * @brief How many sources to ask at the same time on @p processors: two for
 * each, and no more than 16.
 *
 * Those asked together share the processors while the time of each runs, and
 * each can hold a few descriptors and processes.
 */
[[nodiscard]] std::size_t sourcesAskedAtOnce(unsigned processors);

/**
 * @brief Ask @p sources for their descriptions, up to @p mostAtOnce of them,
 * which is at least 1, at the same time.
 *
 * Each source is called once, possibly on another thread. An exception a
 * source throws is thrown again once no source is running.
 *
 * @return The descriptions, in the order of @p sources.
 */
[[nodiscard]] std::vector<std::string> askDescriptions(std::span<const CommandEntry::DescriptionSource> sources, std::size_t mostAtOnce);

}  // namespace scrap::Command
