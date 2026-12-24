#include "build/BuildOutput.h"

#include "build/BuildLock.h"
#include "file/FileLock.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>

using namespace scrap::Build;
using scrap::File::FileLock;
using scrap::TestSupport::TempDirectory;

namespace {

const std::function<void(const std::filesystem::path&)> ExpectNoWaitFor = [](const std::filesystem::path& directory) {
    ADD_FAILURE() << "waited for " << directory;
};

/// Whether the lock of @p directory is held.
bool isLocked(const std::filesystem::path& directory)
{
    const auto tried = FileLock::tryAcquire(directory / LockFileName);
    return tried.has_value() && ! tried->has_value();
}

}  // namespace

/**
 * A directory is removed with everything below it.
 */
TEST(BuildOutputTest, RemovesTheDirectoryWithWhatItHolds)
{
    const TempDirectory temp;
    temp.writeFile("build/debug/bin/app", "binary");
    temp.writeFile("build/other/notes.txt", "kept by someone else");

    const auto removed = removeOutput(temp.path() / "build");

    ASSERT_TRUE(removed.has_value());
    EXPECT_EQ(*removed, OutputRemoval::Removed);
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "build"));
}

/**
 * Locked build directories are removed, with what lies beside them.
 */
TEST(BuildOutputTest, RemovesLockedBuildDirectoriesAndWhatLiesBesideThem)
{
    const TempDirectory temp;
    for (const char* const profile : { "debug", "release" }) {
        const std::string directory = std::string{ "build/" } + profile;
        temp.writeFile(directory + "/" + std::string{ LockFileName }, "");
        temp.writeFile(directory + "/bin/app", "binary");
    }
    temp.writeFile("build/environment/debug.toml", "record");

    const auto removed = removeOutput(temp.path() / "build");

    ASSERT_TRUE(removed.has_value());
    EXPECT_EQ(*removed, OutputRemoval::Removed);
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "build"));
}

/**
 * A path with nothing at it is not a failure.
 */
TEST(BuildOutputTest, ReportsThatNothingIsThere)
{
    const TempDirectory temp;

    const auto removed = removeOutput(temp.path() / "build");

    ASSERT_TRUE(removed.has_value());
    EXPECT_EQ(*removed, OutputRemoval::NothingThere);
}

/**
 * A link at the path is removed, and what it points to is left alone.
 */
TEST(BuildOutputTest, RemovesALinkWithoutFollowingIt)
{
    const TempDirectory temp;
    temp.writeFile("elsewhere/kept.txt", "kept");
    std::filesystem::create_directory_symlink(temp.path() / "elsewhere", temp.path() / "build");

    const auto removed = removeOutput(temp.path() / "build");

    ASSERT_TRUE(removed.has_value());
    EXPECT_EQ(*removed, OutputRemoval::Removed);
    std::error_code ec;
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::symlink_status(temp.path() / "build", ec)));
    EXPECT_TRUE(std::filesystem::is_regular_file(temp.path() / "elsewhere" / "kept.txt"));
}

/**
 * A link below the directory is removed, and what it points to is left alone.
 */
TEST(BuildOutputTest, LeavesWhatALinkInsidePointsTo)
{
    const TempDirectory temp;
    temp.writeFile("elsewhere/kept.txt", "kept");
    temp.makeDirectory("build");
    std::filesystem::create_directory_symlink(temp.path() / "elsewhere", temp.path() / "build" / "link");

    const auto removed = removeOutput(temp.path() / "build");

    ASSERT_TRUE(removed.has_value());
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "build"));
    EXPECT_TRUE(std::filesystem::is_regular_file(temp.path() / "elsewhere" / "kept.txt"));
}

/**
 * A regular file at the path was not written by a build, so it is kept.
 */
TEST(BuildOutputTest, RefusesAFileThatIsNotADirectory)
{
    const TempDirectory temp;
    temp.writeFile("build", "a file of the user's");

    const auto removed = removeOutput(temp.path() / "build");

    ASSERT_FALSE(removed.has_value());
    EXPECT_EQ(removed.error().problem, OutputRemovalProblem::NotADirectory);
    EXPECT_EQ(removed.error().path, temp.path() / "build");
    EXPECT_EQ(temp.readFile("build"), "a file of the user's");
}

/**
 * A directory whose entries cannot be removed is reported with the reason.
 */
TEST(BuildOutputTest, ReportsWhatItCannotRemove)
{
    const TempDirectory temp;
    temp.writeFile("build/locked/app", "binary");
    const std::filesystem::path locked = temp.path() / "build" / "locked";

    std::error_code ec;
    std::filesystem::permissions(locked, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec, ec);
    ASSERT_FALSE(ec) << ec.message();
    // A user who writes the directory anyway, root among them, cannot observe
    // the failure; the fixture is restored before skipping so it can be removed.
    if (std::ofstream{ locked / "probe" }) {
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);
        GTEST_SKIP() << "this user writes a directory with no write permission";
    }

    const auto removed = removeOutput(temp.path() / "build");

    std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);

    ASSERT_FALSE(removed.has_value());
    EXPECT_EQ(removed.error().problem, OutputRemovalProblem::CannotRemove);
    EXPECT_EQ(removed.error().path, temp.path() / "build");
    EXPECT_TRUE(removed.error().code);
}

/**
 * The lock files stay while something else is still to be removed.
 */
TEST(BuildOutputTest, KeepsEveryLockWhenWhatLiesBesideCannotBeRemoved)
{
    const TempDirectory temp;
    const auto names = { "debug", "release", "alpha", "bravo", "charlie", "delta", "echo", "foxtrot" };
    for (const char* const name : names) {
        temp.writeFile(std::string{ "build/" } + name + "/" + std::string{ LockFileName }, "");
    }
    temp.writeFile("build/locked/app", "binary");
    const std::filesystem::path locked = temp.path() / "build" / "locked";

    std::error_code ec;
    std::filesystem::permissions(locked, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec, ec);
    ASSERT_FALSE(ec) << ec.message();
    // A user who writes the directory anyway, root among them, cannot observe
    // the failure; the fixture is restored before skipping so it can be removed.
    if (std::ofstream{ locked / "probe" }) {
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);
        GTEST_SKIP() << "this user writes a directory with no write permission";
    }

    const auto removed = removeOutput(temp.path() / "build");

    std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);

    ASSERT_FALSE(removed.has_value());
    EXPECT_EQ(removed.error().problem, OutputRemovalProblem::CannotRemove);
    for (const char* const name : names) {
        EXPECT_TRUE(std::filesystem::is_regular_file(temp.path() / "build" / name / LockFileName)) << name;
    }
}

TEST(BuildOutputTest, LocksEveryBuildDirectoryOfAProjectThatWasBuilt)
{
    const TempDirectory temp;
    std::filesystem::create_directories(temp.path() / "build" / "debug");

    const auto locks = lockEveryBuildDirectory(temp.path(), ExpectNoWaitFor);

    EXPECT_EQ(locks.size(), 2U);
    EXPECT_TRUE(isLocked(temp.path() / "build" / "debug"));
    EXPECT_TRUE(isLocked(temp.path() / "build" / "release"));
}

TEST(BuildOutputTest, LocksNothingInAProjectThatWasNotBuilt)
{
    const TempDirectory temp;

    EXPECT_TRUE(lockEveryBuildDirectory(temp.path(), ExpectNoWaitFor).empty());

    EXPECT_FALSE(std::filesystem::exists(temp.path() / "build"));
}

/**
 * What a link in place of the output directory points to is locked where it
 * was built in, and otherwise left as it is.
 */
TEST(BuildOutputTest, CreatesNothingWhereTheOutputDirectoryLinksTo)
{
    const TempDirectory temp;
    std::filesystem::create_directories(temp.path() / "elsewhere" / "debug");
    std::ofstream{ temp.path() / "elsewhere" / "debug" / LockFileName } << "";
    std::filesystem::create_directory_symlink(temp.path() / "elsewhere", temp.path() / "build");

    const auto locks = lockEveryBuildDirectory(temp.path(), ExpectNoWaitFor);

    EXPECT_EQ(locks.size(), 1U);
    EXPECT_TRUE(isLocked(temp.path() / "elsewhere" / "debug"));
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "elsewhere" / "release"));
}
