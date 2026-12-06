#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Environment {

/**
 * @brief One part of the environment a command ran in, such as the version
 *        of the C library, and what it was.
 */
struct RecordedItem {
    std::string name;
    std::string value;

    [[nodiscard]] bool operator==(const RecordedItem&) const = default;
};

/**
 * @brief A part of the environment that is not what it was when it was
 *        recorded.
 */
struct EnvironmentChange {
    std::string name;
    std::string before;
    std::string after;

    [[nodiscard]] bool operator==(const EnvironmentChange&) const = default;
};

/**
 * @brief Read the text of an environment record.
 *
 * The record is a TOML table of strings, one key for each item. A key whose
 * value is not a string is passed over.
 *
 * @return The items, sorted by name, or nothing when the text is not TOML.
 */
[[nodiscard]] std::optional<std::vector<RecordedItem>> parseEnvironmentRecord(std::string_view text);

/**
 * @brief The text of an environment record that holds @p items.
 */
[[nodiscard]] std::string renderEnvironmentRecord(const std::vector<RecordedItem>& items);

/**
 * @brief The items of @p current that @p recorded holds with another value,
 *        in the order of @p current.
 *
 * An item only one of them holds is no change: what a command looks at can
 * differ from one run to the next, as when a build moves from the compiler
 * of the system to an installed toolchain.
 */
[[nodiscard]] std::vector<EnvironmentChange> changesSince(const std::vector<RecordedItem>& recorded, const std::vector<RecordedItem>& current);

}  // namespace scrap::Environment
