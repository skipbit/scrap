#include "environment/EnvironmentRecord.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Environment {

std::optional<std::vector<RecordedItem>> parseEnvironmentRecord(const std::string_view text)
{
    const toml::parse_result parsed = toml::parse(text);
    if (! parsed) {
        return std::nullopt;
    }
    std::vector<RecordedItem> items;
    for (const auto& [key, node] : parsed.table()) {
        if (const std::optional<std::string> value = node.value_exact<std::string>(); value.has_value()) {
            items.push_back(RecordedItem{ .name = std::string{ key.str() }, .value = *value });
        }
    }
    std::ranges::sort(items, {}, &RecordedItem::name);
    return items;
}

std::string renderEnvironmentRecord(const std::vector<RecordedItem>& items)
{
    toml::table table;
    for (const RecordedItem& item : items) {
        table.insert_or_assign(item.name, item.value);
    }
    std::ostringstream written;
    written << table;
    std::string text = written.str();
    if (! text.empty()) {
        text += '\n';
    }
    return text;
}

std::vector<EnvironmentChange> changesSince(const std::vector<RecordedItem>& recorded, const std::vector<RecordedItem>& current)
{
    std::vector<EnvironmentChange> changes;
    for (const RecordedItem& now : current) {
        const auto before = std::ranges::find(recorded, now.name, &RecordedItem::name);
        if ((before != recorded.end()) && (before->value != now.value)) {
            changes.push_back(EnvironmentChange{ .name = now.name, .before = before->value, .after = now.value });
        }
    }
    return changes;
}

}  // namespace scrap::Environment
