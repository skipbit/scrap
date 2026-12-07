#include "environment/EnvironmentRecordFile.h"

#include "environment/EnvironmentRecord.h"
#include "file/WholeFile.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <system_error>
#include <vector>

namespace scrap::Environment {

namespace {

/**
 * The items recorded at @p file, or nothing when there is no record that
 * can be read.
 */
std::optional<std::vector<RecordedItem>> recordAt(const std::filesystem::path& file)
{
    const auto text = File::readWholeFile(file);
    if (! text.has_value()) {
        return std::nullopt;
    }
    return parseEnvironmentRecord(*text);
}

/**
 * Whether @p recorded holds the same items as @p current, whatever their
 * order.
 */
bool holdsTheSame(std::vector<RecordedItem> recorded, std::vector<RecordedItem> current)
{
    std::ranges::sort(recorded, {}, &RecordedItem::name);
    std::ranges::sort(current, {}, &RecordedItem::name);
    return recorded == current;
}

/**
 * @p current, followed by the items of @p recorded it does not name.
 */
std::vector<RecordedItem> keptWith(const std::vector<RecordedItem>& recorded, const std::vector<RecordedItem>& current)
{
    std::vector<RecordedItem> kept = current;
    for (const RecordedItem& item : recorded) {
        if (! std::ranges::contains(current, item.name, &RecordedItem::name)) {
            kept.push_back(item);
        }
    }
    return kept;
}

}  // anonymous namespace

EnvironmentUpdate updateEnvironmentRecord(const std::filesystem::path& file, const std::vector<RecordedItem>& current)
{
    const std::optional<std::vector<RecordedItem>> recorded = recordAt(file);
    const std::vector<RecordedItem> kept = recorded.has_value() ? keptWith(*recorded, current) : current;
    if (recorded.has_value() && holdsTheSame(*recorded, kept)) {
        return {};
    }
    EnvironmentUpdate update{ .changes = recorded.has_value() ? changesSince(*recorded, current) : std::vector<EnvironmentChange>{}, .writeError = {} };
    std::filesystem::create_directories(file.parent_path(), update.writeError);
    if (! update.writeError) {
        update.writeError = File::replaceFile(file, renderEnvironmentRecord(kept));
    }
    return update;
}

}  // namespace scrap::Environment
