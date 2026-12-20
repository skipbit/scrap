#include "command/DependencyResolution.h"

#include "command/DependencyOptions.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "project/ProjectLoader.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <string>

using namespace scrap::Command;
using namespace scrap::Project;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * A lockfile that fixes the dependency a at the commit of 40 times @p digit.
 */
Lockfile fixedAt(const char digit)
{
    return { .dependencies = { LockedDependency{ .name = "a", .source = LockedGit{ .source = { .repository = "https://example.org/a.git", .point = GitPointKind::Branch, .pointName = "main" }, .commit = std::string(40, digit) } } } };
}

/**
 * A project in a directory of its own, with its scrap.lock.
 */
class WriteLockfileTest : public ::testing::Test {
protected:
    /**
     * Have scrap.lock hold @p lockfile, as another command would.
     */
    void hold(const Lockfile& lockfile) const
    {
        ASSERT_FALSE(storeLockfile(_directory.path(), lockfile));
    }

    /**
     * What scrap.lock holds now.
     */
    Lockfile held() const
    {
        return loadLockfile(_directory.path()).value().value_or(Lockfile{});
    }

    /**
     * Write @p lockfile where @p before was read, and return what was
     * reported, or "<written>" when nothing failed.
     */
    std::string write(const Lockfile& before, const Lockfile& lockfile) const
    {
        const LoadedProject project{ .root = _directory.path(), .manifest = {} };
        testing::internal::CaptureStderr();
        const auto written = writeLockfile(project, before, lockfile, DependencyOptions{});
        const std::string reported = testing::internal::GetCapturedStderr();
        return written.has_value() ? "<written>" + reported : reported;
    }

private:
    TempDirectory _directory;
};

}  // namespace

TEST_F(WriteLockfileTest, WritesWhatDiffersFromWhatWasRead)
{
    EXPECT_EQ(write({}, fixedAt('a')), "<written>");
    EXPECT_EQ(held(), fixedAt('a'));
    EXPECT_EQ(write(fixedAt('a'), fixedAt('b')), "<written>");
    EXPECT_EQ(held(), fixedAt('b'));
}

/**
 * A command that changes nothing leaves what another wrote meanwhile.
 */
TEST_F(WriteLockfileTest, LeavesALaterChangeWhenThereIsNothingToWrite)
{
    hold(fixedAt('b'));

    EXPECT_EQ(write(fixedAt('a'), fixedAt('a')), "<written>");
    EXPECT_EQ(held(), fixedAt('b'));
}

/**
 * A change of another command is not overwritten. One that fixes the same is
 * no conflict.
 */
TEST_F(WriteLockfileTest, RefusesToOverwriteALaterChange)
{
    hold(fixedAt('b'));

    EXPECT_EQ(write(fixedAt('a'), fixedAt('c')), "error: cannot write scrap.lock: it has changed since this command read it\nhint: run the command again\n");
    EXPECT_EQ(held(), fixedAt('b'));
    EXPECT_EQ(write(fixedAt('a'), fixedAt('b')), "<written>");
}
