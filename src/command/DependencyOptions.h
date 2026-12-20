#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace scrap::Command {

struct ParsedOptions;

/// The option that stops a command when scrap.lock has to be updated.
inline constexpr std::string_view LockedOption = "locked";

/// The option that stops a command when a dependency has to be fetched.
inline constexpr std::string_view OfflineOption = "offline";

/**
 * @brief How the dependencies of a project are obtained.
 */
struct DependencyOptions {
    bool locked = false;   ///< Leave scrap.lock as it is; what would change it is an error.
    bool offline = false;  ///< Use only what the store holds; what has to be fetched is an error.
    /// The dependencies being updated by name, for the hint that another has
    /// to be updated along with them.
    std::vector<std::string> updating;
};

/**
 * @brief The dependency options among those of a command.
 */
[[nodiscard]] DependencyOptions requestedDependencyOptions(const ParsedOptions& options);

}  // namespace scrap::Command
