#include "file/FileLock.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>

using scrap::File::FileLock;
using scrap::TestSupport::TempDirectory;

namespace {

/// Whether another open of @p file finds it locked.
bool lockedElsewhere(const std::filesystem::path& file)
{
    const int descriptor = ::open(file.c_str(), O_RDWR | O_CLOEXEC);
    if (descriptor < 0) {
        ADD_FAILURE() << "cannot open " << file;
        return false;
    }
    const bool locked = ::flock(descriptor, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    ::close(descriptor);
    return locked;
}

}  // anonymous namespace

TEST(FileLockTest, CreatesAMissingFileAndHoldsTheLock)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";

    const auto lock = FileLock::acquire(file);

    ASSERT_TRUE(lock.has_value());
    EXPECT_TRUE(std::filesystem::exists(file));
    EXPECT_TRUE(lockedElsewhere(file));
}

TEST(FileLockTest, ReleasesTheLockAndKeepsTheFileWhenDestroyed)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";

    {
        const auto lock = FileLock::acquire(file);
        ASSERT_TRUE(lock.has_value());
    }

    EXPECT_FALSE(lockedElsewhere(file));
    EXPECT_TRUE(std::filesystem::exists(file));
}

TEST(FileLockTest, StaysHeldWhenMoved)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";
    std::optional<FileLock> moved;

    {
        auto lock = FileLock::acquire(file);
        ASSERT_TRUE(lock.has_value());
        moved.emplace(std::move(*lock));
    }

    EXPECT_TRUE(lockedElsewhere(file));
    moved.reset();
    EXPECT_FALSE(lockedElsewhere(file));
}

TEST(FileLockTest, WaitsWhileAnotherHoldsTheLock)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";
    const int other = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    ASSERT_GE(other, 0);
    ASSERT_EQ(::flock(other, LOCK_EX), 0);
    std::atomic<bool> acquired = false;

    std::thread waiting{ [&file, &acquired] {
        const auto lock = FileLock::acquire(file);
        acquired = lock.has_value();
    } };
    std::this_thread::sleep_for(std::chrono::milliseconds{ 100 });
    const bool acquiredWhileHeld = acquired;
    ::close(other);
    waiting.join();

    EXPECT_FALSE(acquiredWhileHeld);
    EXPECT_TRUE(acquired);
}

TEST(FileLockTest, ReportsADirectoryThatIsMissing)
{
    const TempDirectory temp;

    const auto lock = FileLock::acquire(temp.path() / "missing" / "lock");

    ASSERT_FALSE(lock.has_value());
    EXPECT_EQ(lock.error(), std::make_error_code(std::errc::no_such_file_or_directory));
}

TEST(FileLockTest, TryingTakesAFreeLock)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";

    const auto lock = FileLock::tryAcquire(file);

    ASSERT_TRUE(lock.has_value());
    EXPECT_TRUE(lock->has_value());
    EXPECT_TRUE(lockedElsewhere(file));
}

TEST(FileLockTest, TryingReturnsNothingWhileAnotherHoldsTheLock)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";
    const auto held = FileLock::acquire(file);
    ASSERT_TRUE(held.has_value());

    const auto lock = FileLock::tryAcquire(file);

    ASSERT_TRUE(lock.has_value());
    EXPECT_FALSE(lock->has_value());
    EXPECT_TRUE(lockedElsewhere(file));
}

TEST(FileLockTest, TryingReportsADirectoryThatIsMissing)
{
    const TempDirectory temp;

    const auto lock = FileLock::tryAcquire(temp.path() / "missing" / "lock");

    ASSERT_FALSE(lock.has_value());
    EXPECT_EQ(lock.error(), std::make_error_code(std::errc::no_such_file_or_directory));
}

TEST(FileLockTest, IsOnTheFileItLocksUntilThatIsRemoved)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";
    const auto lock = FileLock::acquire(file);
    ASSERT_TRUE(lock.has_value());

    EXPECT_EQ(lock->isOn(file), true);
    std::filesystem::remove(file);
    EXPECT_EQ(lock->isOn(file), false);
    const auto replaced = FileLock::acquire(file);
    ASSERT_TRUE(replaced.has_value());
    EXPECT_EQ(lock->isOn(file), false);
    EXPECT_EQ(replaced->isOn(file), true);
}

TEST(FileLockTest, ReportsAFileItCannotCompareWith)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";
    const auto lock = FileLock::acquire(file);
    ASSERT_TRUE(lock.has_value());

    const auto isOn = lock->isOn(file / "below");

    ASSERT_FALSE(isOn.has_value());
    EXPECT_EQ(isOn.error(), std::make_error_code(std::errc::not_a_directory));
}

/**
 * Those who share a directory by their umask can all take the lock.
 */
TEST(FileLockTest, LeavesWhoMayWriteTheFileToTheUmask)
{
    const TempDirectory temp;
    const auto file = temp.path() / "lock";

    const mode_t before = ::umask(0002);
    const auto lock = FileLock::acquire(file);
    ::umask(before);

    ASSERT_TRUE(lock.has_value());
    const auto permissions = std::filesystem::status(file).permissions();
    EXPECT_NE(permissions & std::filesystem::perms::group_write, std::filesystem::perms::none);
    EXPECT_EQ(permissions & std::filesystem::perms::others_write, std::filesystem::perms::none);
}
