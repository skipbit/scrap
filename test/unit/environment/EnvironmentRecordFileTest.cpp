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

/**
 * An item a run does not tell stays recorded, and a later run that tells it
 * again is compared with its last value.
 */
TEST(EnvironmentRecordFileTest, KeepsAnItemARunDoesNotTell)
{
    const TempDirectory temp;
    const std::filesystem::path file = temp.path() / "record.toml";
    const std::vector<RecordedItem> withCompiler{ { .name = "glibc", .value = "2.39" }, { .name = "cxx-compiler", .value = "gcc 13.3.0" } };
    std::ignore = updateEnvironmentRecord(file, withCompiler);

    EXPECT_TRUE(updateEnvironmentRecord(file, After).empty());
    EXPECT_EQ(parseEnvironmentRecord(temp.readFile(file)), parseEnvironmentRecord(renderEnvironmentRecord(withCompiler)));

    const std::vector<RecordedItem> upgraded{ { .name = "glibc", .value = "2.39" }, { .name = "cxx-compiler", .value = "gcc 14.2.0" } };
    const std::vector<EnvironmentChange> expected{ { .name = "cxx-compiler", .before = "gcc 13.3.0", .after = "gcc 14.2.0" } };
    EXPECT_EQ(updateEnvironmentRecord(file, upgraded), expected);
}
