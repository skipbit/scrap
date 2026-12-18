#include "store/GitStore.h"

#include "git/GitFetch.h"
#include "store/SourceEntries.h"
#include "support/GitTestRepository.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <variant>

using scrap::Git::CommitNotFound;
using scrap::Git::GitError;
using scrap::Git::RefKind;
using scrap::Git::RefNotFound;
using scrap::Store::GitStoreSource;
using scrap::Store::obtainGitCommit;
using scrap::Store::resolveGitRef;
using scrap::Store::StoreNotWritable;
using scrap::TestSupport::directoriesOfPath;
using scrap::TestSupport::GitTestRepository;
using scrap::TestSupport::GitTestSettings;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * A repository of one commit, and a scrap home to keep it in.
 */
class GitStoreTest : public ::testing::Test {
protected:
    [[nodiscard]] GitStoreSource source() const
    {
        return { .scrapHome = _temp.path() / "scrap", .repository = _repository.url(), .searchPaths = directoriesOfPath() };
    }

    [[nodiscard]] const std::string& commit() const
    {
        return _commit;
    }

    [[nodiscard]] std::filesystem::path sources() const
    {
        return _temp.path() / "scrap" / "sources";
    }

    [[nodiscard]] std::string read(const std::filesystem::path& file) const
    {
        return _temp.readFile(file);
    }

    [[nodiscard]] bool isWorkLeft() const
    {
        return std::filesystem::exists(sources() / ".work") && ! std::filesystem::is_empty(sources() / ".work");
    }

private:
    [[nodiscard]] std::string commitOneFile() const
    {
        _repository.write("lib/lib.h", "int f();\n");
        return _repository.commit();
    }

    TempDirectory _temp;
    GitTestSettings _settings{ _temp.makeDirectory("home") };
    GitTestRepository _repository{ _temp.path() / "repository" };
    std::string _commit = commitOneFile();
};

}  // anonymous namespace

TEST_F(GitStoreTest, KeepsTheFilesOfACommitByItsId)
{
    const auto resolved = resolveGitRef(source(), RefKind::Branch, "main");
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ(*resolved, commit());

    const auto stored = obtainGitCommit(source(), *resolved);

    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(*stored, sources() / "git" / commit());
    EXPECT_EQ(read(*stored / "lib" / "lib.h"), "int f();\n");
    EXPECT_FALSE(isWorkLeft());
}

/**
 * A commit held is used without the git command, without its repository and
 * without writing to the store, so that one that is read-only serves it.
 */
TEST_F(GitStoreTest, UsesACommitItHoldsAsItIs)
{
    const auto first = obtainGitCommit(source(), commit());
    ASSERT_TRUE(first.has_value());
    const std::filesystem::path lock = sources() / "git" / (commit() + ".lock");
    ASSERT_TRUE(std::filesystem::remove(lock));
    const GitStoreSource unreachable{ .scrapHome = source().scrapHome, .repository = "file:///nowhere", .searchPaths = {} };

    const auto second = obtainGitCommit(unreachable, commit());

    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*second, *first);
    EXPECT_FALSE(std::filesystem::exists(lock));
}

TEST_F(GitStoreTest, KeepsNothingOfACommitItCannotFetch)
{
    const std::string absent(40, '1');

    const auto stored = obtainGitCommit(source(), absent);
    const auto resolved = resolveGitRef(source(), RefKind::Tag, "absent");

    ASSERT_FALSE(stored.has_value());
    const auto* notStored = std::get_if<GitError>(&stored.error());
    ASSERT_NE(notStored, nullptr);
    EXPECT_TRUE(std::holds_alternative<CommitNotFound>(*notStored));
    ASSERT_FALSE(resolved.has_value());
    const auto* notResolved = std::get_if<GitError>(&resolved.error());
    ASSERT_NE(notResolved, nullptr);
    EXPECT_TRUE(std::holds_alternative<RefNotFound>(*notResolved));
    EXPECT_FALSE(std::filesystem::exists(sources() / "git" / absent));
    EXPECT_FALSE(isWorkLeft());
}

TEST_F(GitStoreTest, ReportsAStoreItCannotWrite)
{
    std::filesystem::create_directories(sources().parent_path());
    std::filesystem::create_symlink("/dev/null", sources());

    const auto stored = obtainGitCommit(source(), commit());

    ASSERT_FALSE(stored.has_value());
    EXPECT_TRUE(std::holds_alternative<StoreNotWritable>(stored.error()));
}

TEST_F(GitStoreTest, ReclaimsWorkADayOld)
{
    const std::filesystem::path stopped = sources() / ".work" / "git-1-0";
    const std::filesystem::path running = sources() / ".work" / "git-2-0";
    std::filesystem::create_directories(stopped);
    std::filesystem::create_directories(running);
    std::filesystem::last_write_time(stopped, std::filesystem::file_time_type::clock::now() - std::chrono::hours{ 25 });

    ASSERT_TRUE(obtainGitCommit(source(), commit()).has_value());

    EXPECT_FALSE(std::filesystem::exists(stopped));
    EXPECT_TRUE(std::filesystem::exists(running));
}

TEST_F(GitStoreTest, TakesTurnsOnACommit)
{
    const GitStoreSource from = source();
    bool firstObtained = false;
    bool secondObtained = false;

    std::thread first([&] {
        firstObtained = obtainGitCommit(from, commit()).has_value();
    });
    std::thread second([&] {
        secondObtained = obtainGitCommit(from, commit()).has_value();
    });
    first.join();
    second.join();

    EXPECT_TRUE(firstObtained);
    EXPECT_TRUE(secondObtained);
}
