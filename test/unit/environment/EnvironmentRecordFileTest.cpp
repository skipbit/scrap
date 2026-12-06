#include "environment/EnvironmentRecordFile.h"

#include "environment/EnvironmentRecord.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <tuple>
#include <vector>

using namespace scrap::Environment;
using scrap::TestSupport::TempDirectory;

namespace {

const std::vector<RecordedItem> Before{ { .name = "glibc", .value = "2.35" } };
const std::vector<RecordedItem> After{ { .name = "glibc", .value = "2.39" } };

}  // anonymous namespace

/**
 * The first run records what it found, in a directory it makes, and warns
 * of nothing.
 */
TEST(EnvironmentRecordFileTest, RecordsTheFirstRunWithoutAChange)
{
    const TempDirectory temp;
    const std::filesystem::path file = temp.path() / "build" / "environment" / "debug.toml";

    EXPECT_TRUE(updateEnvironmentRecord(file, Before).empty());
    EXPECT_EQ(parseEnvironmentRecord(temp.readFile(file)), Before);
}

/**
 * A change is told once: the record then holds what was found, so the next
 * run finds no change.
 */
TEST(EnvironmentRecordFileTest, TellsAChangeOnce)
{
    const TempDirectory temp;
    const std::filesystem::path file = temp.path() / "record.toml";
    std::ignore = updateEnvironmentRecord(file, Before);

    const std::vector<EnvironmentChange> expected{ { .name = "glibc", .before = "2.35", .after = "2.39" } };
    EXPECT_EQ(updateEnvironmentRecord(file, After), expected);
    EXPECT_TRUE(updateEnvironmentRecord(file, After).empty());
    EXPECT_EQ(parseEnvironmentRecord(temp.readFile(file)), After);
}

/**
 * A record that cannot be read is no change, and is replaced.
 */
TEST(EnvironmentRecordFileTest, ReplacesARecordItCannotRead)
{
    const TempDirectory temp;
    const std::filesystem::path file = temp.writeFile("record.toml", "glibc = \"2.35\n");

    EXPECT_TRUE(updateEnvironmentRecord(file, After).empty());
    EXPECT_EQ(parseEnvironmentRecord(temp.readFile(file)), After);
}
