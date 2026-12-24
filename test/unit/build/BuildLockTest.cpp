#include "build/BuildLock.h"

#include "file/FileLock.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <thread>

using namespace scrap::Build;
using scrap::File::FileLock;
using scrap::TestSupport::TempDirectory;

namespace {

const std::function<void()> ExpectNoWait = [] {
    ADD_FAILURE() << "waited for a lock no other holds";
};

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

TEST(BuildLockTest, CreatesTheDirectoryAndHoldsItsLock)
{
    const TempDirectory temp;
    const auto directory = temp.path() / "build" / "debug";

    {
        const auto lock = lockBuildDirectory(directory, ExpectNoWait);
        ASSERT_TRUE(lock.has_value());
        EXPECT_TRUE(isLocked(directory));
    }

    EXPECT_FALSE(isLocked(directory));
}

TEST(BuildLockTest, LocksEachDirectoryOnItsOwn)
{
    const TempDirectory temp;

    const auto debug = lockBuildDirectory(temp.path() / "debug", ExpectNoWait);
    const auto release = lockBuildDirectory(temp.path() / "release", ExpectNoWait);

    EXPECT_TRUE(debug.has_value());
    EXPECT_TRUE(release.has_value());
}

/**
 * The holder removes the directory, as a clean does, so the file waited for
 * is no longer the one the next command would lock.
 */
TEST(BuildLockTest, WaitsOnceAndLocksTheDirectoryMadeAnewWhenItWasRemoved)
{
    const TempDirectory temp;
    const auto directory = temp.path() / "debug";
    auto held = std::make_optional(lockBuildDirectory(directory, ExpectNoWait));
    ASSERT_TRUE(held->has_value());
    std::atomic<int> waits = 0;
    std::atomic<bool> locked = false;
    std::atomic<bool> heldAnew = false;

    std::thread waiting{ [&] {
        const auto lock = lockBuildDirectory(directory, [&waits] {
            ++waits;
        });
        locked = lock.has_value();
        heldAnew = isLocked(directory);
    } };
    while (waits == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{ 100 });
    const bool lockedWhileHeld = locked;
    std::filesystem::remove_all(directory);
    held.reset();
    waiting.join();

    EXPECT_FALSE(lockedWhileHeld);
    EXPECT_TRUE(locked);
    EXPECT_TRUE(heldAnew);
    EXPECT_EQ(waits, 1);
}

TEST(BuildLockTest, LocksEveryBuildDirectoryOfAProjectThatWasBuilt)
{
    const TempDirectory temp;
    std::filesystem::create_directories(temp.path() / "build" / "debug");

    const auto locks = lockEveryBuildDirectory(temp.path(), ExpectNoWaitFor);

    EXPECT_EQ(locks.size(), 2U);
    EXPECT_TRUE(isLocked(temp.path() / "build" / "debug"));
    EXPECT_TRUE(isLocked(temp.path() / "build" / "release"));
}

TEST(BuildLockTest, LocksNothingInAProjectThatWasNotBuilt)
{
    const TempDirectory temp;

    EXPECT_TRUE(lockEveryBuildDirectory(temp.path(), ExpectNoWaitFor).empty());

    EXPECT_FALSE(std::filesystem::exists(temp.path() / "build"));
}

/**
 * What a link in place of the output directory points to is locked where it
 * was built in, and otherwise left as it is.
 */
TEST(BuildLockTest, CreatesNothingWhereTheOutputDirectoryLinksTo)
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

TEST(BuildLockTest, ReportsADirectoryThatCannotBeCreated)
{
    const TempDirectory temp;
    std::ofstream{ temp.path() / "build" } << "a file";

    const auto lock = lockBuildDirectory(temp.path() / "build" / "debug", ExpectNoWait);

    ASSERT_FALSE(lock.has_value());
    EXPECT_EQ(lock.error().step, BuildLockStep::CreateDirectory);
    EXPECT_EQ(lock.error().path, temp.path() / "build" / "debug");
    EXPECT_TRUE(lock.error().code);
}

TEST(BuildLockTest, ReportsALockFileThatCannotBeOpened)
{
    const TempDirectory temp;
    std::filesystem::create_directory(temp.path() / LockFileName);

    const auto lock = lockBuildDirectory(temp.path(), ExpectNoWait);

    ASSERT_FALSE(lock.has_value());
    EXPECT_EQ(lock.error().step, BuildLockStep::LockFile);
    EXPECT_EQ(lock.error().path, temp.path() / LockFileName);
}
