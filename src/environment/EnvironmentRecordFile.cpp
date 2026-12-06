#include "environment/EnvironmentRecordFile.h"

#include "environment/EnvironmentRecord.h"
#include "file/WholeFile.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <system_error>
#include <tuple>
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

}  // anonymous namespace

std::vector<EnvironmentChange> updateEnvironmentRecord(const std::filesystem::path& file, const std::vector<RecordedItem>& current)
{
    const std::optional<std::vector<RecordedItem>> recorded = recordAt(file);
    if (recorded.has_value() && holdsTheSame(*recorded, current)) {
        return {};
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (! ec) {
        std::ignore = File::replaceFile(file, renderEnvironmentRecord(current));
    }
    return recorded.has_value() ? changesSince(*recorded, current) : std::vector<EnvironmentChange>{};
}

}  // namespace scrap::Environment
