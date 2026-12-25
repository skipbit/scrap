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
#include <system_error>
#include <thread>

using namespace scrap::Build;
using scrap::File::FileLock;
using scrap::TestSupport::TempDirectory;

namespace {

const std::function<void()> ExpectNoWait = [] {
    ADD_FAILURE() << "waited for a lock no other holds";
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

/**
 * A clean that ends removes the emptied parent, which may come between the
 * steps that create the directory.
 */
TEST(BuildLockTest, LocksTheDirectoryWhileItsParentIsRemoved)
{
    const TempDirectory temp;
    const auto parent = temp.path() / "build";
    std::atomic<bool> done = false;
    std::thread removing{ [&] {
        while (! done) {
            std::error_code ignored;
            std::filesystem::remove(parent, ignored);
            std::this_thread::sleep_for(std::chrono::microseconds{ 20 });
        }
    } };

    int failures = 0;
    for (int round = 0; round < 1000; ++round) {
        if (! lockBuildDirectory(parent / "debug", ExpectNoWait).has_value()) {
            ++failures;
        }
        std::error_code ignored;
        std::filesystem::remove_all(parent / "debug", ignored);
    }
    done = true;
    removing.join();

    EXPECT_EQ(failures, 0);
}

TEST(BuildLockTest, ReportsALockFileThatCanNeverBeCreated)
{
    const TempDirectory temp;
    std::filesystem::create_symlink(temp.path() / "missing" / "file", temp.path() / LockFileName);

    const auto lock = lockBuildDirectory(temp.path(), ExpectNoWait);

    ASSERT_FALSE(lock.has_value());
    EXPECT_EQ(lock.error().step, BuildLockStep::LockFile);
    EXPECT_EQ(lock.error().code, std::make_error_code(std::errc::no_such_file_or_directory));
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
