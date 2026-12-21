#include "project/Lockfile.h"

#include "project/DependencyGraph.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace scrap::Project;
using scrap::TestSupport::TempDirectory;

namespace {

constexpr std::string_view LockfilePath = "scrap.lock";

/// A hash of an archive as the lockfile writes it.
const std::string HashOfA = "sha256:" + std::string(64, 'a');

/// A commit as the lockfile writes it.
const std::string CommitOfB(40, 'b');

constexpr std::string_view Repository = "https://example.org/cli11.git";

/**
 * A lockfile with one dependency of each kind.
 */
Lockfile lockfileOfEachKind()
{
    return Lockfile{ .dependencies = {
                         LockedDependency{ .name = "archive", .source = LockedUrl{ .url = "https://example.org/a.tar.gz", .hash = HashOfA } },
                         LockedDependency{ .name = "cli11", .source = LockedGit{ .source = { .repository = std::string{ Repository }, .point = GitPointKind::Tag, .pointName = "v2.5.0" }, .commit = CommitOfB } },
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
 * A git dependency is written with the tag, branch or commit its manifest
 * names, if any, and read back with it.
 */
TEST(LockfileTest, KeepsWhatAGitDependencyNames)
{
    const auto lockfileWith = [](const GitPointKind point, const std::string& name) {
        return Lockfile{ .dependencies = { LockedDependency{ .name = "cli11", .source = LockedGit{ .source = { .repository = std::string{ Repository }, .point = point, .pointName = name }, .commit = CommitOfB } } } };
    };
    const auto expectKept = [](const Lockfile& lockfile, const std::string& line) {
        const std::string text = renderLockfile(lockfile);
        EXPECT_TRUE(text.contains(line)) << text;
        const auto read = parseLockfile(text, LockfilePath);
        ASSERT_TRUE(read.has_value()) << describe(read.error());
        EXPECT_EQ(*read, lockfile);
    };

    expectKept(lockfileWith(GitPointKind::Tag, "v2.5.0"), "\ntag = 'v2.5.0'\n");
    expectKept(lockfileWith(GitPointKind::Branch, "main"), "\nbranch = 'main'\n");
    expectKept(lockfileWith(GitPointKind::Commit, CommitOfB), "\nrev = '" + CommitOfB + "'\n");
    EXPECT_EQ(renderLockfile(lockfileWith(GitPointKind::DefaultBranch, {})),
              "version = 1\n\n[[dependency]]\ncommit = '" + CommitOfB + "'\ngit = 'https://example.org/cli11.git'\nname = 'cli11'\n");
}

/**
 * The commit is a full id, as it names a place in the store.
 */
TEST(LockfileTest, ReportsACommitOfAnotherForm)
{
    const auto faultOfCommit = [](const std::string& commit) {
        return faultOf("version = 1\n[[dependency]]\nname = 'a'\ngit = 'g'\ncommit = '" + commit + "'\n");
    };
    const std::string fault = "scrap.lock:5:10: error: dependency.commit: must be 40 or 64 lowercase hexadecimal digits";

    EXPECT_EQ(faultOfCommit(CommitOfB), "<read>");
    EXPECT_EQ(faultOfCommit(std::string(64, 'b')), "<read>");
    EXPECT_EQ(faultOfCommit("89abcdef"), fault);
    EXPECT_EQ(faultOfCommit(std::string(40, 'B')), fault);
    EXPECT_EQ(faultOfCommit("../../" + std::string(34, 'b')), fault);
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
 * The toolchain is written between the version and the dependencies, with a
 * digest for each OS and architecture, and read back.
 */
TEST(LockfileTest, FixesAToolchainByItsVersionAndDigests)
{
    const Lockfile lockfile{ .toolchain = LockedToolchain{ .name = "llvm@18.1.8", .digests = { { "linux-x86_64", HashOfA }, { "darwin-aarch64", "sha256:" + std::string(64, 'c') } } },
                             .dependencies = { LockedDependency{ .name = "mylib", .source = LockedPath{ .path = "../mylib" } } } };
    const std::string text = renderLockfile(lockfile);

    EXPECT_EQ(text,
              "version = 1\n\n[toolchain]\nname = 'llvm@18.1.8'\n\n[toolchain.digest]\ndarwin-aarch64 = 'sha256:" + std::string(64, 'c') + "'\nlinux-x86_64 = '" + HashOfA + "'\n\n[[dependency]]\nname = 'mylib'\npath = '../mylib'\n");
    EXPECT_EQ(parseLockfile(text, LockfilePath).value(), lockfile);
}

/**
 * The compiler of the system is written by its name alone.
 */
TEST(LockfileTest, FixesNoVersionOfTheSystem)
{
    const Lockfile lockfile{ .toolchain = LockedToolchain{ .name = "system", .digests = {} }, .dependencies = {} };
    const std::string text = renderLockfile(lockfile);

    EXPECT_EQ(text, "version = 1\n\n[toolchain]\nname = 'system'\n");
    EXPECT_EQ(parseLockfile(text, LockfilePath).value(), lockfile);
}

/**
 * A toolchain that fixes no version, or no digest to check it by, is reported.
 */
TEST(LockfileTest, ReportsAToolchainItCannotRead)
{
    const std::string named = "version = 1\n[toolchain]\nname = 'gcc@15.2.0'\n";

    EXPECT_EQ(faultOf("version = 1\ntoolchain = 'gcc@15.2.0'\n"), "scrap.lock:2:13: error: toolchain: must be a table");
    EXPECT_EQ(faultOf("version = 1\n[toolchain]\nname = 'gcc'\n"), "scrap.lock:3:8: error: toolchain.name: must have a version");
    EXPECT_EQ(faultOf(named), "scrap.lock:2:1: error: toolchain.digest: required key is missing");
    EXPECT_EQ(faultOf(named + "digest = {}\n"), "scrap.lock:4:10: error: toolchain.digest: must be a table with a digest for each OS and architecture, such as linux-x86_64");
    EXPECT_EQ(faultOf(named + "digest = { '../x' = '" + HashOfA + "' }\n"), "scrap.lock:4:21: error: toolchain.digest: must name an OS and an architecture, such as linux-x86_64");
    EXPECT_EQ(faultOf(named + "digest = { linux-x86_64 = 'abc' }\n"), "scrap.lock:4:27: error: toolchain.digest.linux-x86_64: must be sha256: followed by 64 lowercase hexadecimal digits");
    EXPECT_EQ(faultOf(named + "hash = 'abc'\n"), "scrap.lock:4:8: error: toolchain.hash: unknown key; expected one of name digest");
    EXPECT_EQ(faultOf("version = 1\n[toolchain]\nname = 'system'\ndigest = {}\n"), "scrap.lock:4:10: error: toolchain.digest: is not used, as system has no version to fix");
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
    EXPECT_EQ(faultOf("version = 1\nregistry = 'x'\n"), "scrap.lock:2:12: error: registry: unknown key; expected one of version toolchain dependency");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\nname = 'a'\ngit = 'g'\npath = 'p'\n"), "scrap.lock:2:1: error: dependency: must name one of git, url or path");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\nname = 'a'\n"), "scrap.lock:2:1: error: dependency: must name one of git, url or path");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\nname = 'a'\ngit = 'g'\n"), "scrap.lock:2:1: error: dependency.commit: required key is missing");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\npath = 'p'\n"), "scrap.lock:2:1: error: dependency.name: required key is missing");
    EXPECT_EQ(faultOf("version = 1\n[[dependency]]\nname = 'a'\npath = 'p'\nsha = 'x'\n"),
              "scrap.lock:5:7: error: dependency.sha: unknown key; expected one of name git tag branch rev commit url hash path");
}

/**
 * The hash of an archive is sha256: and 64 lowercase hexadecimal digits, as
 * it is written.
 */
TEST(LockfileTest, ReportsAHashOfAnotherForm)
{
    const auto faultOfHash = [](const std::string& hash) {
        return faultOf("version = 1\n[[dependency]]\nname = 'a'\nurl = 'u'\nhash = '" + hash + "'\n");
    };
    const std::string fault = "scrap.lock:5:8: error: dependency.hash: must be sha256: followed by 64 lowercase hexadecimal digits";

    EXPECT_EQ(faultOfHash(HashOfA), "<read>");
    EXPECT_EQ(faultOfHash("sha256:0123"), fault);
    EXPECT_EQ(faultOfHash(std::string(64, 'a')), fault);
    EXPECT_EQ(faultOfHash("sha256:" + std::string(64, 'A')), fault);
    EXPECT_EQ(faultOfHash("sha256:../../" + std::string(58, 'a')), fault);
}

/**
 * A fetched dependency is fixed by the URL and the hash of its archive, which
 * fixes what it holds too, and any other by its path.
 */
TEST(LockfileTest, FixesAFetchedDependencyByItsArchive)
{
    ResolvedDependency fetched{};
    fetched.name = "a";
    fetched.root = "/home/u/.scrap/sources/url/x";
    fetched.fetched = FetchedArchive{ .url = "https://example.org/a.tar.gz", .sha256 = std::string(64, 'a') };
    ResolvedDependency local{};
    local.name = "b";
    local.root = "../b";
    ResolvedDependency held{};
    held.name = "c";
    held.root = "/home/u/.scrap/sources/url/x/vendor/c";
    held.partOf = "a";

    const Lockfile lockfile = lockfileOf(DependencyGraph{ .dependencies = { held, local, fetched } }, std::nullopt);

    EXPECT_EQ(lockfile.dependencies,
              (std::vector<LockedDependency>{ LockedDependency{ .name = "a", .source = LockedUrl{ .url = "https://example.org/a.tar.gz", .hash = HashOfA } },
                                              LockedDependency{ .name = "b", .source = LockedPath{ .path = "../b" } } }));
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

/**
 * The hash of an archive is what the lockfile fixes for that name at that URL
 * alone.
 */
TEST(LockfileTest, FixesTheHashOfAnArchiveForItsNameAndUrl)
{
    const Lockfile lockfile = lockfileOfEachKind();

    EXPECT_EQ(lockedSha256Of(lockfile, "archive", "https://example.org/a.tar.gz"), std::string(64, 'a'));
    EXPECT_EQ(lockedSha256Of(lockfile, "archive", "https://example.org/b.tar.gz"), std::nullopt);
    EXPECT_EQ(lockedSha256Of(lockfile, "other", "https://example.org/a.tar.gz"), std::nullopt);
    EXPECT_EQ(lockedSha256Of(lockfile, "mylib", "../mylib"), std::nullopt);
    EXPECT_EQ(lockedSha256Of(lockfile, "cli11", "https://example.org/cli11.git"), std::nullopt);
}

/**
 * A git dependency is fixed by its commit, with what named it.
 */
TEST(LockfileTest, FixesAGitDependencyByItsCommit)
{
    const GitSource source{ .repository = "https://example.org/a.git", .point = GitPointKind::Branch, .pointName = "main" };
    ResolvedDependency fetched{};
    fetched.name = "a";
    fetched.root = "/home/u/.scrap/sources/git/x";
    fetched.fetched = FetchedCommit{ .source = source, .commit = std::string(40, 'a') };

    const Lockfile lockfile = lockfileOf(DependencyGraph{ .dependencies = { fetched } }, std::nullopt);

    EXPECT_EQ(lockfile.dependencies, (std::vector<LockedDependency>{ LockedDependency{ .name = "a", .source = LockedGit{ .source = source, .commit = std::string(40, 'a') } } }));
}

/**
 * A commit is fixed for the name, the repository and what named it alone.
 */
TEST(LockfileTest, FixesACommitForItsNameAndSource)
{
    const GitSource source{ .repository = "https://example.org/a.git", .point = GitPointKind::Tag, .pointName = "v1" };
    const Lockfile lockfile{ .dependencies = { LockedDependency{ .name = "a", .source = LockedGit{ .source = source, .commit = std::string(40, 'a') } },
                                               LockedDependency{ .name = "b", .source = LockedPath{ .path = "../b" } } } };
    GitSource moved = source;
    moved.repository = "https://example.org/b.git";
    GitSource branch = source;
    branch.point = GitPointKind::Branch;
    GitSource later = source;
    later.pointName = "v2";

    EXPECT_EQ(lockedCommitOf(lockfile, "a", source), std::string(40, 'a'));
    EXPECT_EQ(lockedCommitOf(lockfile, "a", moved), std::nullopt);
    EXPECT_EQ(lockedCommitOf(lockfile, "a", branch), std::nullopt);
    EXPECT_EQ(lockedCommitOf(lockfile, "a", later), std::nullopt);
    EXPECT_EQ(lockedCommitOf(lockfile, "b", source), std::nullopt);
    EXPECT_EQ(lockedCommitOf(lockfile, "c", source), std::nullopt);
}

/**
 * The commits of all git dependencies are left out, or of those named; an
 * archive and a path stay whether named or not.
 */
TEST(LockfileTest, LeavesOutTheCommitsOfGitDependencies)
{
    const Lockfile lockfile = lockfileOfEachKind();
    const Lockfile withoutGit{ .dependencies = { lockfile.dependencies.front(), lockfile.dependencies.back() } };

    EXPECT_EQ(withoutCommits(lockfile), withoutGit);
    EXPECT_EQ(withoutCommitsOf(lockfile, {}), lockfile);
    EXPECT_EQ(withoutCommitsOf(lockfile, { "cli11", "archive", "mylib" }), withoutGit);
    EXPECT_EQ(withoutCommitsOf(lockfile, { "archive", "mylib" }), lockfile);
}
