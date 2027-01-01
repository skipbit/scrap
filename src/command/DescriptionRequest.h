#pragma once

#include "command/CommandEntry.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace scrap::Command {

/// The most sources asked at the same time. Each one asked can hold a few
/// descriptors and processes, and shares the processors with the others while
/// its time runs.
inline constexpr std::size_t MostAskedAtOnce = 16;

/**
 * @brief Ask @p sources for their descriptions, up to MostAskedAtOnce of them
 * at the same time.
 *
 * Each source is called once, possibly on another thread. An exception a
 * source throws is thrown again once no source is running.
 *
 * @return The descriptions, in the order of @p sources.
 */
[[nodiscard]] std::vector<std::string> askDescriptions(std::span<const CommandEntry::DescriptionSource> sources);

}  // namespace scrap::Command
