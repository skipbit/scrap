#include "git/GitFetch.h"

#include "support/GitTestRepository.h"
#include "support/ScopedVariable.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace scrap::Git;
using scrap::TestSupport::directoriesOfPath;
using scrap::TestSupport::GitTestRepository;
using scrap::TestSupport::GitTestSettings;
using scrap::TestSupport::ScopedVariable;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * Directories to keep repositories in and to fetch to, with git reading the
 * settings of the test alone.
 */
class GitFetchTest : public ::testing::Test {
protected:
    [[nodiscard]] std::filesystem::path in(const std::string& name) const
    {
        return _temp.path() / name;
    }

    /// A remote with a new directory to work in.
    Remote remoteAt(const std::string& repository)
    {
        return { .repository = repository, .searchPaths = directoriesOfPath(), .workDirectory = _temp.makeDirectory("work" + std::to_string(++_works)) };
    }

    /// Place @p commit in a new directory, which is returned.
    std::filesystem::path place(const std::string& repository, const std::string& commit)
    {
        const Remote remote = remoteAt(repository);
        const std::filesystem::path destination = _temp.makeDirectory("placed" + std::to_string(_works));
        const auto placed = placeCommit(remote, commit, destination);
        EXPECT_TRUE(placed.has_value()) << outputOf(placed);
        return destination;
    }

    template <typename Value>
    static std::string outputOf(const std::expected<Value, GitError>& result)
    {
        if (result.has_value()) {
            return {};
        }
        const auto* failed = std::get_if<GitFailed>(&result.error());
        return failed == nullptr ? "error " + std::to_string(result.error().index()) : failed->output;
    }

    void setUserSetting(const std::string& text) const
    {
        static_cast<void>(_temp.writeFile("home/.gitconfig", text));
    }

    /// Let git fetch the submodules of a repository from this machine.
    void allowSubmodulesOnDisk() const
    {
        setUserSetting("[protocol \"file\"]\n\tallow = always\n");
    }

    /// Commit @p submodules, each a path and the commit that belongs there,
    /// with @p settings as .gitmodules.
    static std::string commitSubmodules(const GitTestRepository& repository, const std::string& settings, const std::vector<std::pair<std::string, std::string>>& submodules)
    {
        repository.write(".gitmodules", settings);
        repository.git("add .gitmodules");
        for (const auto& [path, commit] : submodules) {
            repository.git(std::string{ "update-index --add --cacheinfo 160000," }.append(commit).append(",").append(path));
        }
        repository.git("commit -q -m submodules");
        return repository.git("rev-parse HEAD");
    }

    /// Write a hook that leaves the file "hook-ran" when it runs.
    void writeHook(const std::string& name) const
    {
        static_cast<void>(_temp.writeScript("hooks/" + name, "touch '" + in("hook-ran").string() + "'\n"));
    }

    [[nodiscard]] std::string read(const std::filesystem::path& file) const
    {
        return _temp.readFile(file);
    }

private:
    TempDirectory _temp;
    GitTestSettings _settings{ _temp.makeDirectory("home") };
    std::size_t _works = 0;
};

}  // anonymous namespace

/**
 * A branch and the default branch stand for their heads, and a tag for the
 * commit it was put on, whether or not it is annotated.
 */
TEST_F(GitFetchTest, ResolvesWhatNamesACommit)
{
    const GitTestRepository repository{ in("repository") };
    repository.write("file", "1");
    const std::string first = repository.commit();
    repository.git("tag light");
    repository.git("tag -a -m note annotated");
    repository.git("branch old");
    repository.write("file", "2");
    const std::string second = repository.commit();
    const auto resolved = [&](const RefKind kind, const std::string& name) {
        const auto commit = resolveRef(remoteAt(repository.url()), kind, name);
        EXPECT_TRUE(commit.has_value()) << outputOf(commit);
        return commit.value_or("");
    };

    EXPECT_EQ(resolved(RefKind::DefaultBranch, ""), second);
    EXPECT_EQ(resolved(RefKind::Branch, "main"), second);
    EXPECT_EQ(resolved(RefKind::Branch, "old"), first);
    EXPECT_EQ(resolved(RefKind::Tag, "light"), first);
    EXPECT_EQ(resolved(RefKind::Tag, "annotated"), first);
}

/**
 * A name is looked for as the kind it was written as and in full: git itself
 * would take the end of a longer name for it.
 */
TEST_F(GitFetchTest, ReportsARefTheRepositoryDoesNotHave)
{
    const GitTestRepository repository{ in("repository") };
    repository.commit();
    repository.git("tag release");
    repository.git("update-ref refs/other/refs/tags/hidden HEAD");
    const auto missing = [&](const RefKind kind, const std::string& name) {
        const auto commit = resolveRef(remoteAt(repository.url()), kind, name);
        const auto* error = commit.has_value() ? nullptr : std::get_if<RefNotFound>(&commit.error());
        return (error != nullptr) && (error->kind == kind) && (error->name == name) && (error->repository == repository.url());
    };

    EXPECT_TRUE(missing(RefKind::Branch, "release"));
    EXPECT_TRUE(missing(RefKind::Tag, "main"));
    EXPECT_TRUE(missing(RefKind::Tag, "hidden"));
    EXPECT_TRUE(missing(RefKind::Tag, "rel*"));

    const GitTestRepository empty{ in("empty") };
    const auto head = resolveRef(remoteAt(empty.url()), RefKind::DefaultBranch, "");
    ASSERT_FALSE(head.has_value());
    EXPECT_TRUE(std::holds_alternative<RefNotFound>(head.error()));
}

/**
 * Files arrive as recorded whatever the repository and the user ask git to
 * do to them, and nothing of git itself arrives.
 */
TEST_F(GitFetchTest, PlacesFilesAsRecorded)
{
    const GitTestRepository repository{ in("repository") };
    const std::string mark = "$"
                             "Id$ text\n";
    repository.write("lines.txt", mark);
    repository.write("program.sh", "#!/bin/sh\n");
    std::filesystem::permissions(in("repository/program.sh"), std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
    std::filesystem::create_symlink("lines.txt", in("repository/link"));
    repository.commit();
    repository.write(".gitattributes", "* text eol=crlf ident filter=shout\nlines.txt export-ignore\n");
    repository.git("add .gitattributes");
    repository.git("commit -q -m attributes");
    const std::string commit = repository.git("rev-parse HEAD");
    setUserSetting("[core]\n\tautocrlf = true\n\tsymlinks = false\n[filter \"shout\"]\n\tsmudge = tr a-z A-Z\n\trequired = true\n");

    const std::filesystem::path placed = place(repository.url(), commit);

    EXPECT_EQ(read(placed / "lines.txt"), mark);
    EXPECT_EQ(read(placed / "program.sh"), "#!/bin/sh\n");
    EXPECT_NE(std::filesystem::status(placed / "program.sh").permissions() & std::filesystem::perms::owner_exec, std::filesystem::perms::none);
    EXPECT_EQ(std::filesystem::read_symlink(placed / "link"), "lines.txt");
    EXPECT_FALSE(std::filesystem::exists(placed / ".git"));
}

/**
 * A commit that no branch heads is fetched by its id, and from a server that
 * refuses that, with the branches and tags that hold it.
 */
TEST_F(GitFetchTest, PlacesACommitTheServerGivesOnlyWithItsBranch)
{
    const GitTestRepository repository{ in("repository") };
    repository.write("file", "old");
    const std::string old = repository.commit();
    repository.write("file", "new");
    repository.commit();

    EXPECT_EQ(read(place(repository.url(), old) / "file"), "old");

    // Version 0 of the protocol gives by id only what heads a branch or a tag.
    setUserSetting("[protocol]\n\tversion = 0\n");
    EXPECT_EQ(read(place(repository.url(), old) / "file"), "old");
}

/**
 * A commit the repository lacks is told apart from a repository that cannot
 * be reached, whose report holds what git wrote.
 */
TEST_F(GitFetchTest, ReportsWhatCannotBeFetched)
{
    const GitTestRepository repository{ in("repository") };
    repository.commit();
    const std::string absent(40, '1');

    const auto missing = placeCommit(remoteAt(repository.url()), absent, in("unused"));
    ASSERT_FALSE(missing.has_value());
    const auto* commit = std::get_if<CommitNotFound>(&missing.error());
    ASSERT_NE(commit, nullptr) << outputOf(missing);
    EXPECT_EQ(commit->commit, absent);

    const std::string nowhere = "file://" + in("nowhere").string();
    const auto unreached = placeCommit(remoteAt(nowhere), absent, in("unused"));
    ASSERT_FALSE(unreached.has_value());
    const auto* failed = std::get_if<GitFailed>(&unreached.error());
    ASSERT_NE(failed, nullptr);
    EXPECT_EQ(failed->repository, nowhere);
    EXPECT_TRUE(failed->output.contains("nowhere")) << failed->output;
    EXPECT_FALSE(resolveRef(remoteAt(nowhere), RefKind::DefaultBranch, "").has_value());
}

/**
 * A repository that uses SHA-256 is fetched by its longer ids.
 */
TEST_F(GitFetchTest, PlacesACommitOfASha256Repository)
{
    const GitTestRepository repository{ in("repository"), "sha256" };
    repository.write("file", "content");
    const std::string commit = repository.commit();
    ASSERT_EQ(commit.size(), 64);

    const auto resolved = resolveRef(remoteAt(repository.url()), RefKind::Branch, "main");
    EXPECT_EQ(resolved.value_or(""), commit) << outputOf(resolved);
    EXPECT_EQ(read(place(repository.url(), commit) / "file"), "content");
}

/**
 * A commit that holds no file places none.
 */
TEST_F(GitFetchTest, PlacesACommitWithoutFiles)
{
    const GitTestRepository repository{ in("repository") };

    EXPECT_TRUE(std::filesystem::is_empty(place(repository.url(), repository.commit())));
}

/**
 * Submodules are placed with the submodules of their own, each at the commit
 * recorded for it, and a relative URL is taken from that of the repository
 * that has it.
 */
TEST_F(GitFetchTest, PlacesSubmodulesAtEveryDepth)
{
    const GitTestRepository inner{ in("group/inner") };
    inner.write("inner.txt", "recorded");
    const std::string innerCommit = inner.commit();
    inner.write("inner.txt", "later");
    inner.commit();
    const GitTestRepository middle{ in("group/middle") };
    middle.write("middle.txt", "middle");
    middle.commit();
    const std::string middleCommit = commitSubmodules(middle, "[submodule \"inner\"]\n\tpath = deps/inner\n\turl = ../inner\n", { { "deps/inner", innerCommit } });
    const GitTestRepository outer{ in("outer") };
    const std::string commit = commitSubmodules(outer, "[submodule \"a.b\"]\n\tpath = third party/middle\n\turl = ./../group/middle\n", { { "'third party/middle'", middleCommit } });
    allowSubmodulesOnDisk();

    const std::filesystem::path placed = place(outer.url(), commit) / "third party/middle";

    EXPECT_EQ(read(placed / "middle.txt"), "middle");
    EXPECT_EQ(read(placed / "deps/inner/inner.txt"), "recorded");
    EXPECT_FALSE(std::filesystem::exists(placed / ".git"));
}

/**
 * A submodule that a recursive clone leaves out is left an empty directory:
 * one whose author turned it off, and one that .gitmodules does not list.
 */
TEST_F(GitFetchTest, LeavesOutTheSubmodulesACloneLeavesOut)
{
    const GitTestRepository part{ in("part") };
    part.write("part.txt", "part");
    const std::string partCommit = part.commit();
    const GitTestRepository listed{ in("listed") };
    const std::string commit = commitSubmodules(listed,
                                                "[submodule \"on\"]\n\tpath = on\n\turl = ../part\n[submodule \"off\"]\n\tpath = off\n\turl = ../part\n\tupdate = none\n",
                                                { { "on", partCommit }, { "off", partCommit }, { "unlisted", partCommit } });
    const GitTestRepository bare{ in("bare") };
    bare.git("update-index --add --cacheinfo 160000," + partCommit + ",unlisted");
    bare.git("commit -q -m submodule");
    allowSubmodulesOnDisk();

    const std::filesystem::path placed = place(listed.url(), commit);

    EXPECT_EQ(read(placed / "on/part.txt"), "part");
    EXPECT_TRUE(std::filesystem::is_empty(placed / "off"));
    EXPECT_TRUE(std::filesystem::is_empty(placed / "unlisted"));
    EXPECT_TRUE(std::filesystem::is_empty(place(bare.url(), bare.git("rev-parse HEAD")) / "unlisted"));
}

/**
 * A submodule that cannot be fetched is an error, which names the repository
 * at fault.
 */
TEST_F(GitFetchTest, ReportsASubmoduleThatCannotBeFetched)
{
    const std::string absent(40, '1');
    const GitTestRepository part{ in("part") };
    part.commit();
    const GitTestRepository outer{ in("outer") };
    const std::string lost = commitSubmodules(outer, "[submodule \"part\"]\n\tpath = part\n\turl = ../part\n", { { "part", absent } });
    const std::string unknown = commitSubmodules(outer, "[submodule \"part\"]\n\tpath = part\n", {});
    const std::string broken = commitSubmodules(outer, "[submodule \"part\"\n", {});
    const auto placing = [&](const std::string& commit) {
        const Remote remote = remoteAt(outer.url());
        const std::filesystem::path destination = remote.workDirectory / "placed";
        std::filesystem::create_directory(destination);
        const auto placed = placeCommit(remote, commit, destination);
        return placed.has_value() ? GitError{ GitNotFound{} } : placed.error();
    };

    // Unless the user allows it, git takes no path on this machine from a repository.
    const GitError refused = placing(lost);
    ASSERT_TRUE(std::holds_alternative<GitFailed>(refused)) << refused.index();
    EXPECT_EQ(std::get<GitFailed>(refused).repository, part.url());
    EXPECT_TRUE(std::get<GitFailed>(refused).output.contains("'file' not allowed")) << std::get<GitFailed>(refused).output;

    allowSubmodulesOnDisk();
    const GitError missing = placing(lost);
    ASSERT_TRUE(std::holds_alternative<CommitNotFound>(missing)) << missing.index();
    EXPECT_EQ(std::get<CommitNotFound>(missing).repository, part.url());

    const GitError nowhere = placing(unknown);
    ASSERT_TRUE(std::holds_alternative<SubmoduleWithoutUrl>(nowhere)) << nowhere.index();
    EXPECT_EQ(std::get<SubmoduleWithoutUrl>(nowhere).repository, outer.url());
    EXPECT_EQ(std::get<SubmoduleWithoutUrl>(nowhere).path, "part");

    const GitError unreadable = placing(broken);
    ASSERT_TRUE(std::holds_alternative<GitFailed>(unreadable)) << unreadable.index();
    EXPECT_TRUE(std::get<GitFailed>(unreadable).output.contains(".gitmodules")) << std::get<GitFailed>(unreadable).output;
}

/**
 * Submodules are placed alike for a user who has git work on them with the
 * repository that holds them.
 */
TEST_F(GitFetchTest, PlacesSubmodulesForAUserWhoHasGitRecurse)
{
    const GitTestRepository part{ in("part") };
    part.write("part.txt", "part");
    const GitTestRepository outer{ in("outer") };
    const std::string commit = commitSubmodules(outer, "[submodule \"part\"]\n\tpath = part\n\turl = ../part\n", { { "part", part.commit() } });
    setUserSetting("[protocol \"file\"]\n\tallow = always\n[submodule]\n\trecurse = true\n\tactive = .\n");

    EXPECT_EQ(read(place(outer.url(), commit) / "part" / "part.txt"), "part");
}

/**
 * Nothing of the repository scrap is run from, as a git hook runs it, is
 * read or written, and the user's hooks do not run.
 */
TEST_F(GitFetchTest, LeavesTheRepositoryOfTheCallerAlone)
{
    const GitTestRepository repository{ in("repository") };
    repository.write("file", "content");
    const std::string commit = repository.commit();
    writeHook("post-checkout");
    writeHook("reference-transaction");
    setUserSetting("[core]\n\thooksPath = " + in("hooks").string() + "\n");
    const ScopedVariable directory{ "GIT_DIR", in("caller.git").string() };
    const ScopedVariable index{ "GIT_INDEX_FILE", in("caller-index").string() };
    const ScopedVariable tree{ "GIT_WORK_TREE", in("caller-tree").string() };
    const ScopedVariable attributes{ "GIT_ATTR_SOURCE", "HEAD" };

    EXPECT_EQ(resolveRef(remoteAt(repository.url()), RefKind::Branch, "main").value_or(""), commit);
    EXPECT_EQ(read(place(repository.url(), commit) / "file"), "content");

    EXPECT_FALSE(std::filesystem::exists(in("caller.git")));
    EXPECT_FALSE(std::filesystem::exists(in("caller-index")));
    EXPECT_FALSE(std::filesystem::exists(in("caller-tree")));
    EXPECT_FALSE(std::filesystem::exists(in("hook-ran")));
}

/**
 * git is looked for in the search paths alone, when something is fetched.
 */
TEST_F(GitFetchTest, ReportsThatGitIsMissing)
{
    Remote remote = remoteAt("https://example.org/repository.git");
    remote.searchPaths = { in("home") };

    const auto resolved = resolveRef(remote, RefKind::DefaultBranch, "");

    ASSERT_FALSE(resolved.has_value());
    EXPECT_TRUE(std::holds_alternative<GitNotFound>(resolved.error()));
}
