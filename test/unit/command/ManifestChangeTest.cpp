#include "command/ManifestChange.h"

#include "project/Lockfile.h"
#include "project/ProjectLoader.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

using namespace scrap::Command;
using namespace scrap::Project;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * A lockfile that holds one path dependency named @p name.
 */
Lockfile holding(const std::string& name)
{
    return { .dependencies = { LockedDependency{ .name = name, .source = LockedPath{ .path = "../" + name } } } };
}

/**
 * A project whose scrap.toml reads "old" and that has no scrap.lock.
 */
class ManifestChangeTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        _directory.writeFile("scrap.toml", "old");
    }

    /**
     * Change scrap.toml to "new" and scrap.lock to hold a, and return what was
     * reported, or "<written>" when nothing failed.
     */
    std::string write() const
    {
        const LoadedProject project{ .root = _directory.path(), .manifest = {} };
        testing::internal::CaptureStderr();
        const auto written = writeChange(project, { .textBefore = "old", .text = "new", .lockfileBefore = {}, .lockfile = holding("a") });
        const std::string reported = testing::internal::GetCapturedStderr();
        return written.has_value() ? "<written>" + reported : reported;
    }

    std::string manifest() const
    {
        return _directory.readFile("scrap.toml");
    }

    Lockfile lockfile() const
    {
        return loadLockfile(_directory.path()).value().value_or(Lockfile{});
    }

    const TempDirectory& directory() const
    {
        return _directory;
    }

private:
    TempDirectory _directory;
};

}  // namespace

/**
 * Both files are written.
 */
TEST_F(ManifestChangeTest, WritesBothFiles)
{
    EXPECT_EQ(write(), "<written>");
    EXPECT_EQ(manifest(), "new");
    EXPECT_EQ(lockfile(), holding("a"));
}

/**
 * A scrap.toml changed since it was read stays, and so does scrap.lock.
 */
TEST_F(ManifestChangeTest, LeavesAManifestChangedMeanwhile)
{
    directory().writeFile("scrap.toml", "newer");

    EXPECT_EQ(write(), "error: cannot write scrap.toml: it has changed since this command read it\nhint: run the command again\n");
    EXPECT_EQ(manifest(), "newer");
    EXPECT_EQ(lockfile(), Lockfile{});
}

/**
 * When scrap.lock cannot take the change, scrap.toml gets back what it held.
 */
TEST_F(ManifestChangeTest, RestoresTheManifestWhenTheLockfileIsNotWritten)
{
    ASSERT_FALSE(storeLockfile(directory().path(), holding("b")));

    EXPECT_EQ(write(), "error: cannot write scrap.lock: it has changed since this command read it\nhint: run the command again\n");
    EXPECT_EQ(manifest(), "old");
    EXPECT_EQ(lockfile(), holding("b"));
}

/**
 * A scrap.toml that is a symbolic link stays one, and what it points at keeps
 * its permissions.
 */
TEST_F(ManifestChangeTest, KeepsALinkAndItsPermissions)
{
    const std::filesystem::path target = directory().writeFile("shared/manifest.toml", "old");
    const auto permissions = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;
    std::filesystem::permissions(target, permissions);
    const std::filesystem::path link = directory().path() / "scrap.toml";
    std::filesystem::remove(link);
    std::filesystem::create_symlink("shared/manifest.toml", link);

    EXPECT_EQ(write(), "<written>");
    EXPECT_TRUE(std::filesystem::is_symlink(link));
    EXPECT_EQ(directory().readFile(target), "new");
    EXPECT_EQ(std::filesystem::status(target).permissions(), permissions);
}
