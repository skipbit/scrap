#pragma once

#include "environment/EnvironmentRecord.h"

#include <filesystem>
#include <system_error>
#include <vector>

namespace scrap::Environment {

/**
 * @brief What updateEnvironmentRecord() found, and whether it could record
 *        what it was given.
 */
struct EnvironmentUpdate {
    std::vector<EnvironmentChange> changes;  ///< The changes since the record, in the order of the items given.
    std::error_code writeError;              ///< Why the record could not be written, or nothing.
};

/**
 * @brief Compare @p current with the record at @p file, then leave
 *        @p current recorded there.
 *
 * An item the record holds and @p current does not name stays recorded, so
 * a run that does not tell it is followed by one compared with its last
 * value. A record that is missing or cannot be read is no change, so the
 * first run in a place warns of nothing. The record is replaced whole, its
 * directory made when there is none, and only when it does not already hold
 * what it is to hold. One that cannot be written is left as it is: the next
 * run compares with it again, and the reason is returned.
 */
[[nodiscard]] EnvironmentUpdate updateEnvironmentRecord(const std::filesystem::path& file, const std::vector<RecordedItem>& current);

}  // namespace scrap::Environment
