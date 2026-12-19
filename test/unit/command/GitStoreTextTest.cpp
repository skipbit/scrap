#include "command/GitStoreText.h"

#include "git/GitFetch.h"
#include "project/DependencyGraph.h"
#include "store/GitStore.h"
#include "store/SourceEntries.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <system_error>

using namespace scrap::Git;
using scrap::Command::describeGitFailure;
using scrap::Project::ObtainStep;
using scrap::Project::SourceNotObtained;
using scrap::Store::StoreNotWritable;

namespace {

const std::string Repository = "https://example.org/lib.git";
const std::string Part = "https://example.org/part.git";

SourceNotObtained described(const GitError& error)
{
    return describeGitFailure(error, Repository);
}

}  // anonymous namespace

/**
 * A failure of git shows what git wrote, over as many lines as it took, and
 * how to see it again.
 */
TEST(GitStoreTextTest, QuotesWhatGitWrote)
{
    const auto failed = described(GitFailed{ .repository = Repository, .exitCode = 128, .signal = std::nullopt, .output = "fatal: not\x1b found\nfatal: gone\n\n" });

    EXPECT_EQ(failed.step, ObtainStep::Fetch);
    EXPECT_EQ(failed.reason, "git exited with status 128");
    EXPECT_EQ(failed.note, "note: git wrote:\nfatal: not\\x1B found\nfatal: gone\n");
    EXPECT_EQ(failed.hint, "hint: check that git ls-remote 'https://example.org/lib.git' succeeds\n");

    const auto stopped = described(GitFailed{ .repository = Repository, .exitCode = std::nullopt, .signal = 9, .output = "" });
    EXPECT_EQ(stopped.reason, "git was stopped by signal 9");
    EXPECT_EQ(stopped.note, "");
}

TEST(GitStoreTextTest, SaysWhatTheRepositoryDoesNotHave)
{
    EXPECT_EQ(described(RefNotFound{ .repository = Repository, .kind = RefKind::Tag, .name = "v1" }).reason, "the repository has no tag 'v1'");
    EXPECT_EQ(described(RefNotFound{ .repository = Repository, .kind = RefKind::Branch, .name = "dev" }).reason, "the repository has no branch 'dev'");
    EXPECT_EQ(described(RefNotFound{ .repository = Repository, .kind = RefKind::DefaultBranch, .name = {} }).reason, "the repository has no default branch");
    EXPECT_EQ(described(RefNotFound{ .repository = Repository, .kind = RefKind::Tag, .name = "v1" }).hint, "hint: check that git ls-remote 'https://example.org/lib.git' lists what the dependency names\n");
    EXPECT_EQ(described(CommitNotFound{ .repository = Repository, .commit = "abc" }).reason, "the repository has no commit abc");
}

/**
 * A repository the user did not write is said to be that of a submodule.
 */
TEST(GitStoreTextTest, TellsASubmoduleFromTheDependency)
{
    const auto missing = described(CommitNotFound{ .repository = Part, .commit = "abc" });
    EXPECT_EQ(missing.reason, "its submodule from 'https://example.org/part.git': the repository has no commit abc");
    EXPECT_EQ(missing.hint, "hint: name a commit of the dependency whose submodules can be fetched\n");

    EXPECT_EQ(described(GitFailed{ .repository = Part, .exitCode = 128, .signal = std::nullopt, .output = {} }).reason, "its submodule from 'https://example.org/part.git': git exited with status 128");
    EXPECT_EQ(described(SubmoduleWithoutUrl{ .repository = Repository, .path = "deps/part" }).reason, ".gitmodules gives no url for the submodule at 'deps/part'");
}

TEST(GitStoreTextTest, AsksForGitWhenThereIsNone)
{
    const auto missing = described(GitNotFound{});

    EXPECT_EQ(missing.reason, "there is no git command on PATH");
    EXPECT_EQ(missing.hint, "hint: install git, and run the command again\n");
}

TEST(GitStoreTextTest, BlamesTheStoreForWhatThisMachineRefused)
{
    const std::error_code full = std::make_error_code(std::errc::no_space_on_device);

    EXPECT_EQ(describeGitFailure(StoreNotWritable{ .path = "/home/u/.scrap/sources/git", .code = full }, Repository).step, ObtainStep::Store);
    EXPECT_EQ(described(WorkNotWritable{ .path = "/home/u/.scrap/sources/.work/git-1", .code = full }).step, ObtainStep::Store);
}
