#include "project/Lockfile.h"

#include "project/ManifestError.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

using namespace scrap::Project;
using scrap::TestSupport::TempDirectory;

namespace {

constexpr std::string_view LockfilePath = "scrap.lock";

/**
 * A lockfile with one dependency of each kind.
 */
Lockfile lockfileOfEachKind()
{
    return Lockfile{ .dependencies = {
                         LockedDependency{ .name = "archive", .source = LockedUrl{ .url = "https://example.org/a.tar.gz", .hash = "sha256:0123" } },
                         LockedDependency{ .name = "cli11", .source = LockedGit{ .repository = "https://example.org/cli11.git", .commit = "89abcdef" } },
                         LockedDependency{ .name = "mylib", .source = LockedPath{ .path = "../mylib" } },
                     } };
}

/**
 * The error @p text is reported with, or "<read>" when it is read.
 */
std::string faultOf(const std::string_view text)
{
    const auto lockfile = parseLockfile(text, LockfilePath);
    return lockfile.has_value() ? std::string{ "<read>" } : describe(lockfile.error());
}

}  // namespace

/**
 * A path dependency is written with its path alone, after the version.
 */
TEST(LockfileTest, WritesAPathDependencyWithItsPathAlone)
{
    const Lockfile lockfile{ .dependencies = { LockedDependency{ .name = "mylib", .source = LockedPath{ .path = "../mylib" } } } };

    EXPECT_EQ(renderLockfile(lockfile), "version = 1\n\n[[dependency]]\nname = 'mylib'\npath = '../mylib'\n");
}

/**
 * What is written is read back as it was, for each kind of dependency.
 */
TEST(LockfileTest, ReadsBackWhatItWrites)
{
    const Lockfile written = lockfileOfEachKind();

    const auto read = parseLockfile(renderLockfile(written), LockfilePath);

    ASSERT_TRUE(read.has_value()) << describe(read.error());
    EXPECT_EQ(*read, written);
}

/**
 * A version this scrap does not read is reported with the advice to update,
 * whatever else the file holds.
 */
TEST(LockfileTest, ReportsAVersionItDoesNotRead)
{
    EXPECT_EQ(faultOf("version = 2\nregistry = 'x'\n"), "scrap.lock:1:11: error: version: is format 2, which this version of scrap does not read; update scrap");
    EXPECT_EQ(faultOf("[[dependency]]\nname = 'a'\npath = 'a'\n"), "scrap.lock: error: version: required key is missing");
    EXPECT_EQ(faultOf("version = '1'\n"), "scrap.lock:1:11: error: version: must be an integer");
}

/**
 * A dependency names one source with what fixes it, and nothing else.
 */
TEST(LockfileTest, ReportsADependencyItCannotRead)
{
    EXPECT_EQ(faultOf("version = 1\nregistry = 'x'\n"), "scrap.lock:2:12: error: registry: unknown key; expected one of version dependency");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\nname = 'a'\ngit = 'g'\npath = 'p'\n"), "scrap.lock:2:1: error: dependency: must name one of git, url or path");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\nname = 'a'\n"), "scrap.lock:2:1: error: dependency: must name one of git, url or path");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\nname = 'a'\ngit = 'g'\n"), "scrap.lock:2:1: error: dependency.commit: required key is missing");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\npath = 'p'\n"), "scrap.lock:2:1: error: dependency.name: required key is missing");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\nname = 'a'\npath = 'p'\nsha = 'x'\n"),
              "scrap.lock:5:7: error: dependency.sha: unknown key; expected one of name git commit url hash path");
}

/**
 * A project without a lockfile has none to read; one that is written is
 * read back from the project root.
 */
TEST(LockfileTest, LoadsTheLockfileOfAProject)
{
    const TempDirectory project;

    const auto none = loadLockfile(project.path());
    ASSERT_TRUE(none.has_value()) << describe(none.error());
    EXPECT_FALSE(none->has_value());

    ASSERT_FALSE(storeLockfile(project.path(), lockfileOfEachKind()));
    const auto stored = loadLockfile(project.path());
    ASSERT_TRUE(stored.has_value()) << describe(stored.error());
    EXPECT_EQ(*stored, std::optional<Lockfile>{ lockfileOfEachKind() });
}

/**
 * A lockfile that fixes nothing is not written, and removes one that was
 * there.
 */
TEST(LockfileTest, KeepsNoLockfileThatFixesNothing)
{
    const TempDirectory project;
    const std::filesystem::path file = project.path() / LockfilePath;

    ASSERT_FALSE(storeLockfile(project.path(), Lockfile{}));
    EXPECT_FALSE(std::filesystem::exists(file));

    ASSERT_FALSE(storeLockfile(project.path(), lockfileOfEachKind()));
    ASSERT_TRUE(std::filesystem::exists(file));
    ASSERT_FALSE(storeLockfile(project.path(), Lockfile{}));
    EXPECT_FALSE(std::filesystem::exists(file));
}

/**
 * A lockfile that already holds the same text is not written again.
 */
TEST(LockfileTest, LeavesALockfileThatHoldsTheSameText)
{
    const TempDirectory project;
    const std::filesystem::path file = project.path() / LockfilePath;
    ASSERT_FALSE(storeLockfile(project.path(), lockfileOfEachKind()));
    const auto before = std::filesystem::last_write_time(file);
    std::filesystem::last_write_time(file, before - std::chrono::hours{ 1 });

    ASSERT_FALSE(storeLockfile(project.path(), lockfileOfEachKind()));

    EXPECT_EQ(std::filesystem::last_write_time(file), before - std::chrono::hours{ 1 });
}
