#include "environment/EnvironmentRecord.h"

#include <gtest/gtest.h>

#include <vector>

using namespace scrap::Environment;

/**
 * What is written is read back as it was, sorted by name.
 */
TEST(EnvironmentRecordTest, ReadsBackWhatItWrites)
{
    const std::vector<RecordedItem> items{ { .name = "glibc", .value = "2.39" }, { .name = "cxx-compiler", .value = "gcc 14.2.0" } };

    const auto read = parseEnvironmentRecord(renderEnvironmentRecord(items));

    ASSERT_TRUE(read.has_value());
    const std::vector<RecordedItem> sorted{ { .name = "cxx-compiler", .value = "gcc 14.2.0" }, { .name = "glibc", .value = "2.39" } };
    EXPECT_EQ(*read, sorted);
}

/**
 * A record of nothing is empty text, and empty text is a record of nothing.
 */
TEST(EnvironmentRecordTest, AnEmptyRecordIsEmptyText)
{
    EXPECT_EQ(renderEnvironmentRecord({}), "");
    EXPECT_EQ(parseEnvironmentRecord(""), std::vector<RecordedItem>{});
}

/**
 * A key whose value is not a string is passed over; text that is not TOML
 * is no record.
 */
TEST(EnvironmentRecordTest, PassesOverWhatIsNotAString)
{
    const std::vector<RecordedItem> kept{ { .name = "glibc", .value = "2.39" } };
    EXPECT_EQ(parseEnvironmentRecord("glibc = \"2.39\"\nlater = 1\n"), kept);
    EXPECT_EQ(parseEnvironmentRecord("glibc = \"2.39\n"), std::nullopt);
}

/**
 * Only an item both hold with another value is a change, in the order of
 * the current items.
 */
TEST(EnvironmentRecordTest, ReportsTheItemsThatChanged)
{
    const std::vector<RecordedItem> recorded{ { .name = "clang-format", .value = "18.1.3" }, { .name = "glibc", .value = "2.35" }, { .name = "gone", .value = "1" } };
    const std::vector<RecordedItem> current{ { .name = "glibc", .value = "2.39" }, { .name = "new", .value = "1" }, { .name = "clang-format", .value = "22.1.8" } };

    const std::vector<EnvironmentChange> expected{ { .name = "glibc", .before = "2.35", .after = "2.39" },
                                                   { .name = "clang-format", .before = "18.1.3", .after = "22.1.8" } };
    EXPECT_EQ(changesSince(recorded, current), expected);
    EXPECT_TRUE(changesSince(current, current).empty());
}
