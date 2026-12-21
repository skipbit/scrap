#include "command/DependencyUpdateText.h"

#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace scrap::Command;
using namespace scrap::Project;

namespace {

/**
 * The entry of scrap.lock for @p name, at the commit of 40 times @p digit on
 * the branch main.
 */
LockedDependency onMain(std::string name, const char digit)
{
    return { .name = std::move(name), .source = LockedGit{ .source = { .repository = "https://example.org/a.git", .point = GitPointKind::Branch, .pointName = "main" }, .commit = std::string(40, digit) } };
}

/**
 * The dependency @p name, fetched from git as @p point names its commit.
 */
ResolvedDependency fetchedAt(std::string name, const GitPointKind point)
{
    ResolvedDependency dependency{};
    dependency.name = std::move(name);
    dependency.fetched = FetchedCommit{ .source = { .repository = "https://example.org/a.git", .point = point, .pointName = "x" }, .commit = std::string(40, 'a') };
    return dependency;
}

/**
 * A graph with a dependency of each kind, named after it.
 */
DependencyGraph graphOfEachKind()
{
    ResolvedDependency archive{};
    archive.name = "archive";
    archive.fetched = FetchedArchive{ .url = "https://example.org/a.tar.gz", .sha256 = std::string(64, 'a') };
    ResolvedDependency path{};
    path.name = "path";
    ResolvedDependency part{};
    part.name = "part";
    part.partOf = "branch";
    return { .dependencies = { fetchedAt("branch", GitPointKind::Branch), fetchedAt("tag", GitPointKind::Tag), fetchedAt("head", GitPointKind::DefaultBranch), fetchedAt("commit", GitPointKind::Commit), archive, path, part } };
}

}  // namespace

/**
 * What names a tag, a branch or the default branch can be updated, as can
 * what only scrap.lock still holds.
 */
TEST(DependencyUpdateTextTest, AcceptsWhatNamesAMovingCommit)
{
    const Lockfile before{ .dependencies = { onMain("gone", 'a') } };

    for (const std::string name : { "branch", "tag", "head", "gone" }) {
        EXPECT_EQ(renderUpdateRefusal(name, before, graphOfEachKind()), std::nullopt) << name;
    }
}

TEST(DependencyUpdateTextTest, RefusesWhatHasNoCommitToMoveTo)
{
    const std::vector<std::pair<std::string, std::string>> refusals{
        { "commit", "error: cannot update the dependency 'commit': it is declared with the commit to use\nhint: change the rev it is declared with to use another commit\n" },
        { "archive", "error: cannot update the dependency 'archive': it is an archive at a URL\nhint: change the url and sha256 it is declared with to use another archive\n" },
        { "path", "error: cannot update the dependency 'path': it is at a path of this machine, which is used as it is\nhint: leave it out\n" },
        { "part", "error: cannot update the dependency 'part': it is a part of 'branch'\nhint: update 'branch' instead\n" },
        { "nosuch", "error: the project has no dependency 'nosuch'\nhint: name one that scrap.lock holds, or none to update every git dependency\n" },
    };

    for (const auto& [name, text] : refusals) {
        EXPECT_EQ(renderUpdateRefusal(name, Lockfile{}, graphOfEachKind()), text);
    }
}

TEST(DependencyUpdateTextTest, TellsTheChangeOfTheToolchain)
{
    const auto fixing = [](const std::string& name, const char digit) {
        return Lockfile{ .toolchain = LockedToolchain{ .name = name, .digests = { { "linux-x86_64", "sha256:" + std::string(64, digit) } } }, .dependencies = {} };
    };

    EXPECT_EQ(renderLockfileChanges(Lockfile{}, fixing("gcc@15.2.0", 'a')), "Added the toolchain 'gcc@15.2.0'\n");
    EXPECT_EQ(renderLockfileChanges(fixing("gcc@15.2.0", 'a'), fixing("gcc@15.3.0", 'a')), "Updated the toolchain from 'gcc@15.2.0' to 'gcc@15.3.0'\n");
    EXPECT_EQ(renderLockfileChanges(fixing("gcc@15.2.0", 'a'), fixing("gcc@15.2.0", 'b')), "Updated the digests of the toolchain 'gcc@15.2.0'\n");
    EXPECT_EQ(renderLockfileChanges(fixing("gcc@15.2.0", 'a'), Lockfile{}), "Removed the toolchain\n");
}

TEST(DependencyUpdateTextTest, TellsEachChangeOfTheLockfile)
{
    const LockedDependency path{ .name = "path", .source = LockedPath{ .path = "../path" } };
    const LockedDependency otherPath{ .name = "path", .source = LockedPath{ .path = "../other" } };
    const Lockfile before{ .dependencies = { onMain("gone", 'a'), onMain("moved", 'a'), path, onMain("same", 'a') } };
    const Lockfile after{ .dependencies = { onMain("moved", 'b'), onMain("new", 'c'), otherPath, onMain("same", 'a') } };

    EXPECT_EQ(renderLockfileChanges(before, after),
              "Updated 'moved' from aaaaaaaaaaaa to bbbbbbbbbbbb\n"
              "Added 'new' at cccccccccccc\n"
              "Updated 'path'\n"
              "Removed 'gone'\n");
    EXPECT_EQ(renderLockfileChanges(before, before), "Nothing to update: scrap.lock is up to date\n");
}
