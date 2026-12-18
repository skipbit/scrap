#pragma once

#include <string_view>

namespace scrap::Command {

struct ParsedOptions;

/// The option that stops a command when scrap.lock has to be updated.
inline constexpr std::string_view LockedOption = "locked";

/// The option that stops a command when a dependency has to be fetched.
inline constexpr std::string_view OfflineOption = "offline";

/**
 * @brief What obtaining the dependencies of a project may not do.
 */
struct DependencyOptions {
    bool locked = false;   ///< Leave scrap.lock as it is; what would change it is an error.
    bool offline = false;  ///< Use only what the store holds; what has to be fetched is an error.
};

/**
 * @brief The dependency options among those of a command.
 */
[[nodiscard]] DependencyOptions requestedDependencyOptions(const ParsedOptions& options);

}  // namespace scrap::Command
