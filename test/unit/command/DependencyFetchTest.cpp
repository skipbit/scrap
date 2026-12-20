#include "command/DependencyFetch.h"

#include "command/DependencyOptions.h"
#include "command/RuntimeEnvironment.h"
#include "digest/Sha256.h"
#include "fetch/FetchErrorText.h"
#include "fetch/UrlFetch.h"
#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "support/GitTestRepository.h"
#include "support/HttpTestServer.h"
#include "support/StoredGz.h"
#include "support/TarArchiveBuilder.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace scrap::Project;
using scrap::Command::DependencyOptions;
using scrap::Command::RuntimeEnvironment;
using scrap::Command::sourceObtainersFor;
using scrap::TestSupport::directoriesOfPath;
using scrap::TestSupport::GitTestRepository;
using scrap::TestSupport::GitTestSettings;
using scrap::TestSupport::HttpTestResponse;
using scrap::TestSupport::HttpTestServer;
using scrap::TestSupport::storedGz;
using scrap::TestSupport::TempDirectory;
using scrap::TestTar::directoryEntry;
using scrap::TestTar::endMarker;
using scrap::TestTar::fileEntry;

namespace {

const std::string Archive = storedGz(directoryEntry("lib-1.0/") + fileEntry("lib-1.0/scrap.toml", "") + endMarker());

std::string sha256Of(const std::string_view bytes)
{
    scrap::Digest::Sha256 digest;
    digest.update(bytes);
    return digest.hexDigest();
}

HttpTestResponse answering(const int status, std::string body)
{
    return { .status = status, .headers = {}, .body = std::move(body), .stalls = false };
}

/**
 * The environment of a command whose scrap home is @p home.
 */
RuntimeEnvironment environmentAt(const TempDirectory& home)
{
    RuntimeEnvironment env;
    env.scrapHome = home.path();
    return env;
}

/**
 * The request of the project app for lib from @p url.
 */
DependencyRequest libFrom(const std::string& url)
{
    return DependencyRequest{ .name = "lib", .requiredBy = "app", .path = {}, .remote = UrlSource{ .url = url, .sha256 = std::nullopt } };
}

/**
 * What obtaining lib from @p server at /lib.tar.gz with @p sha256 gives, with
 * what @p lockfile fixes, and what it writes on standard error.
 */
std::pair<std::expected<UnpackedArchive, SourceNotObtained>, std::string> obtainLib(const RuntimeEnvironment& env,
                                                                                    const HttpTestServer& server,
                                                                                    std::optional<std::string> sha256,
                                                                                    const Lockfile& lockfile = {},
                                                                                    const DependencyOptions& options = {})
{
    const std::string url = server.url("/lib.tar.gz");
    testing::internal::CaptureStderr();
    auto obtained = sourceObtainersFor(env, lockfile, options).archive(libFrom(url), UrlSource{ .url = url, .sha256 = std::move(sha256) });
    return { std::move(obtained), testing::internal::GetCapturedStderr() };
}

/**
 * Why @p lib, as obtainLib() gives it, was not obtained; empty when it was.
 */
std::string reasonOf(const std::pair<std::expected<UnpackedArchive, SourceNotObtained>, std::string>& lib)
{
    return lib.first.has_value() ? std::string{} : lib.first.error().reason;
}

/**
 * A lockfile that fixes lib from @p url at @p hex.
 */
Lockfile fixingLib(const std::string& url, const std::string& hex)
{
    return Lockfile{ .dependencies = { LockedDependency{ .name = "lib", .source = LockedUrl{ .url = url, .hash = "sha256:" + hex } } } };
}

}  // anonymous namespace

/**
 * A dependency is unpacked in the store below the scrap home, and its root is
 * the one directory its archive holds.
 */
TEST(DependencyFetchTest, UnpacksADependencyBelowTheScrapHome)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, sha256Of(Archive));

    ASSERT_TRUE(obtained.has_value());
    EXPECT_EQ(obtained->root, home.path() / "sources" / "url" / sha256Of(Archive) / "lib-1.0");
    EXPECT_EQ(obtained->sha256, sha256Of(Archive));
    EXPECT_EQ(warned, "");
}

/**
 * A dependency whose manifest states no sha256 is used, with a warning that
 * gives the one its archive has.
 */
TEST(DependencyFetchTest, WarnsOfADependencyWithoutAHash)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, std::nullopt);

    ASSERT_TRUE(obtained.has_value());
    EXPECT_EQ(warned,
              "warning: the dependency 'lib' of 'app' from '" + server.url("/lib.tar.gz") + "' states no sha256, so its archive is used as fetched\n" + "hint: add sha256 = \"" + sha256Of(Archive) + "\" to it to have the archive checked\n");
}

/**
 * An archive that is not the one its hash names is refused with both hashes.
 */
TEST(DependencyFetchTest, SaysWhichHashAnArchiveHas)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });
    const std::string expected(64, 'a');

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, expected);

    ASSERT_FALSE(obtained.has_value());
    EXPECT_EQ(obtained.error().reason, "its archive has the SHA-256 " + sha256Of(Archive) + ", not " + expected);
    EXPECT_EQ(obtained.error().hint, "hint: check that sha256 names the archive the URL serves\n");
}

/**
 * An archive that cannot be fetched says why, as any fetch does.
 */
TEST(DependencyFetchTest, SaysWhyAnArchiveCannotBeFetched)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(404, "") } });

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, std::nullopt);

    ASSERT_FALSE(obtained.has_value());
    const scrap::Fetch::FetchError error = scrap::Fetch::UnexpectedStatus{ .url = server.url("/lib.tar.gz"), .status = 404, .authenticate = {} };
    EXPECT_EQ(obtained.error().reason, scrap::Fetch::describeFetchError(error));
    EXPECT_EQ(warned, "");
}

/**
 * What is not an archive is refused with the kinds of archive it can be.
 */
TEST(DependencyFetchTest, SaysWhatAnArchiveMustBe)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, "<html></html>") } });

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, std::nullopt);

    ASSERT_FALSE(obtained.has_value());
    EXPECT_EQ(obtained.error().reason, "the archive is neither an xz nor a gzip file");
    EXPECT_EQ(obtained.error().hint, "hint: point url at a .tar.xz or .tar.gz archive\n");
}

/**
 * Without a scrap home there is nowhere to keep an archive, and nothing is
 * fetched.
 */
TEST(DependencyFetchTest, NeedsAScrapHome)
{
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });

    const auto [obtained, warned] = obtainLib(RuntimeEnvironment{}, server, std::nullopt);

    ASSERT_FALSE(obtained.has_value());
    EXPECT_EQ(obtained.error().step, ObtainStep::Store);
    EXPECT_EQ(obtained.error().reason, "SCRAP_HOME and HOME are both unset, so there is nowhere to keep it");
    EXPECT_TRUE(server.requestLines().empty());
}

/**
 * A dependency whose manifest states no sha256 takes the one the lockfile
 * fixes, and an archive that is not that one is refused with how to take it.
 */
TEST(DependencyFetchTest, RefusesAnArchiveTheLockfileDoesNotFix)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });
    const std::string fixed(64, 'a');

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, std::nullopt, fixingLib(server.url("/lib.tar.gz"), fixed));

    ASSERT_FALSE(obtained.has_value());
    EXPECT_EQ(obtained.error().reason, "its archive has the SHA-256 " + sha256Of(Archive) + ", not " + fixed + " as scrap.lock fixes it");
    EXPECT_EQ(obtained.error().hint, "hint: if the archive at the URL is meant to change, remove the dependency from scrap.lock and run the command again\n");
}

/**
 * An archive the lockfile fixes is used without fetching once the store
 * holds it, still with the warning that the manifest states no sha256.
 */
TEST(DependencyFetchTest, UsesWhatTheStoreHoldsAtTheHashTheLockfileFixes)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });
    const Lockfile lockfile = fixingLib(server.url("/lib.tar.gz"), sha256Of(Archive));
    ASSERT_TRUE(obtainLib(environmentAt(home), server, std::nullopt, lockfile).first.has_value());

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, std::nullopt, lockfile);

    ASSERT_TRUE(obtained.has_value());
    EXPECT_EQ(server.requestLines().size(), 1U);
    EXPECT_NE(warned.find("states no sha256"), std::string::npos);
}

/**
 * The sha256 a manifest states wins over the hash the lockfile fixes, as the
 * manifest has changed since.
 */
TEST(DependencyFetchTest, TakesTheHashOfTheManifestOverTheLockfile)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, sha256Of(Archive), fixingLib(server.url("/lib.tar.gz"), std::string(64, 'a')));

    ASSERT_TRUE(obtained.has_value());
    EXPECT_EQ(warned, "");
}

/**
 * What the lockfile fixes for another URL is not used, as the manifest has
 * moved the dependency since.
 */
TEST(DependencyFetchTest, IgnoresTheHashTheLockfileFixesForAnotherUrl)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });

    const auto [obtained, warned] = obtainLib(environmentAt(home), server, std::nullopt, fixingLib(server.url("/old.tar.gz"), std::string(64, 'a')));

    ASSERT_TRUE(obtained.has_value());
    EXPECT_EQ(obtained->sha256, sha256Of(Archive));
}

/**
 * With a lockfile that may not change, only an archive it fixes at the hash
 * the manifest states, if any, is used, and no other is fetched.
 */
TEST(DependencyFetchTest, TakesOnlyWhatTheLockfileFixesWhenItIsLocked)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });
    const DependencyOptions locked{ .locked = true, .offline = false, .updating = {} };
    const std::string url = server.url("/lib.tar.gz");
    const std::string notFixed = "scrap.lock does not fix it, and --locked forbids updating that file";

    EXPECT_EQ(reasonOf(obtainLib(environmentAt(home), server, sha256Of(Archive), {}, locked)), notFixed);
    EXPECT_EQ(reasonOf(obtainLib(environmentAt(home), server, sha256Of(Archive), fixingLib(url, std::string(64, 'a')), locked)), notFixed);
    EXPECT_TRUE(server.requestLines().empty());
    EXPECT_EQ(reasonOf(obtainLib(environmentAt(home), server, sha256Of(Archive), fixingLib(url, sha256Of(Archive)), locked)), "");
    EXPECT_EQ(reasonOf(obtainLib(environmentAt(home), server, std::nullopt, fixingLib(url, sha256Of(Archive)), locked)), "");
}

/**
 * Offline, an archive is used when its hash is known and the store holds it,
 * and nothing is fetched.
 */
TEST(DependencyFetchTest, TakesOnlyWhatTheStoreHoldsWhenOffline)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answering(200, Archive) } });
    const DependencyOptions offline{ .locked = false, .offline = true, .updating = {} };

    EXPECT_EQ(reasonOf(obtainLib(environmentAt(home), server, sha256Of(Archive), {}, offline)), "it is not kept on this machine, and --offline forbids using the network");
    EXPECT_EQ(reasonOf(obtainLib(environmentAt(home), server, std::nullopt, {}, offline)), "the SHA-256 of its archive is not known, and --offline forbids using the network");
    EXPECT_TRUE(server.requestLines().empty());

    ASSERT_EQ(reasonOf(obtainLib(environmentAt(home), server, sha256Of(Archive))), "");
    EXPECT_EQ(reasonOf(obtainLib(environmentAt(home), server, sha256Of(Archive), {}, offline)), "");
    EXPECT_EQ(server.requestLines().size(), 1U);
}

namespace {

/**
 * A repository with the tag v1 on its first commit and the branch main on its
 * second, and a scrap home to keep them in.
 */
class GitDependencyFetchTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        _repository.write("version", "1");
        _first = _repository.commit();
        _repository.git("tag v1");
        _repository.write("version", "2");
        _second = _repository.commit();
    }

    [[nodiscard]] GitSource at(const GitPointKind point, const std::string& name) const
    {
        return { .repository = _repository.url(), .point = point, .pointName = name };
    }

    /// What obtaining lib from @p source gives, with what @p lockfile fixes.
    [[nodiscard]] std::expected<StoredCommit, SourceNotObtained> obtain(const GitSource& source, const Lockfile& lockfile = {}, const DependencyOptions& options = {}) const
    {
        RuntimeEnvironment env;
        env.scrapHome = _temp.path() / "scrap";
        env.systemSearchPaths = directoriesOfPath();
        return sourceObtainersFor(env, lockfile, options).commit(DependencyRequest{ .name = "lib", .requiredBy = "app", .path = {}, .remote = source }, source);
    }

    /// The commit obtained from @p source, or the reason there is none.
    [[nodiscard]] std::string commitOf(const GitSource& source, const Lockfile& lockfile = {}, const DependencyOptions& options = {}) const
    {
        const auto obtained = obtain(source, lockfile, options);
        return obtained.has_value() ? obtained->commit : obtained.error().reason;
    }

    /// A lockfile that fixes lib from @p source at @p commit.
    static Lockfile fixing(const GitSource& source, const std::string& commit)
    {
        return Lockfile{ .dependencies = { LockedDependency{ .name = "lib", .source = LockedGit{ .source = source, .commit = commit } } } };
    }

    /// A repository beside the one the fixture makes, whose submodules on this machine git may fetch.
    [[nodiscard]] GitTestRepository makeRepository(const std::string& name) const
    {
        std::ofstream(_temp.path() / "home" / ".gitconfig") << "[protocol \"file\"]\n\tallow = always\n";
        return GitTestRepository{ _temp.path() / name };
    }

    [[nodiscard]] const std::string& first() const
    {
        return _first;
    }

    [[nodiscard]] const std::string& second() const
    {
        return _second;
    }

    [[nodiscard]] std::filesystem::path commits() const
    {
        return _temp.path() / "scrap" / "sources" / "git";
    }

private:
    TempDirectory _temp;
    GitTestSettings _settings{ _temp.makeDirectory("home") };
    GitTestRepository _repository{ _temp.path() / "repository" };
    std::string _first;
    std::string _second;
};

}  // anonymous namespace

/**
 * Each way to name a commit gives the one it stands for, whose files are the
 * root of the dependency.
 */
TEST_F(GitDependencyFetchTest, ObtainsTheCommitAManifestNames)
{
    EXPECT_EQ(commitOf(at(GitPointKind::Tag, "v1")), first());
    EXPECT_EQ(commitOf(at(GitPointKind::Branch, "main")), second());
    EXPECT_EQ(commitOf(at(GitPointKind::Commit, first())), first());
    EXPECT_EQ(commitOf(at(GitPointKind::DefaultBranch, "")), second());

    const auto obtained = obtain(at(GitPointKind::Tag, "v1"));
    ASSERT_TRUE(obtained.has_value());
    EXPECT_EQ(obtained->root, commits() / first());
}

/**
 * A commit the lockfile fixes is used though the branch has moved, and one it
 * fixes for another point is not.
 */
TEST_F(GitDependencyFetchTest, KeepsTheCommitTheLockfileFixes)
{
    const GitSource branch = at(GitPointKind::Branch, "main");

    EXPECT_EQ(commitOf(branch, fixing(branch, first())), first());
    EXPECT_EQ(commitOf(branch, fixing(at(GitPointKind::Tag, "v1"), first())), second());
}

/**
 * With a lockfile that may not change, only a commit it fixes as the manifest
 * names it is used, and the repository is not asked for another.
 */
TEST_F(GitDependencyFetchTest, TakesOnlyWhatTheLockfileFixesWhenItIsLocked)
{
    const DependencyOptions locked{ .locked = true, .offline = false, .updating = {} };
    const GitSource tag = at(GitPointKind::Tag, "v1");
    const std::string notFixed = "scrap.lock does not fix it, and --locked forbids updating that file";

    EXPECT_EQ(commitOf(tag, {}, locked), notFixed);
    EXPECT_EQ(commitOf(at(GitPointKind::Commit, first()), {}, locked), notFixed);
    EXPECT_EQ(commitOf(tag, fixing(at(GitPointKind::Tag, "v0"), first()), locked), notFixed);
    EXPECT_FALSE(std::filesystem::exists(commits()));
    EXPECT_EQ(commitOf(tag, fixing(tag, first()), locked), first());
    EXPECT_EQ(obtain(tag, {}, locked).error().hint, "hint: run the command once without --locked to update scrap.lock\n");
}

/**
 * Offline, a commit is used when it is known and the store holds it, and the
 * repository is asked for nothing.
 */
TEST_F(GitDependencyFetchTest, TakesOnlyWhatTheStoreHoldsWhenOffline)
{
    const DependencyOptions offline{ .locked = false, .offline = true, .updating = {} };
    const GitSource branch = at(GitPointKind::Branch, "main");
    const Lockfile lockfile = fixing(branch, first());

    EXPECT_EQ(commitOf(branch, lockfile, offline), "it is not kept on this machine, and --offline forbids using the network");
    EXPECT_FALSE(std::filesystem::exists(commits()));

    ASSERT_EQ(commitOf(branch, lockfile), first());
    EXPECT_EQ(commitOf(branch, lockfile, offline), first());
    EXPECT_EQ(commitOf(at(GitPointKind::Commit, first()), {}, offline), first());
    EXPECT_EQ(commitOf(branch, {}, offline), "the commit it names is not known, and --offline forbids using the network");
    EXPECT_EQ(obtain(branch, {}, offline).error().hint, "hint: run the command once without --offline to fetch it\n");
}

/**
 * A commit the lockfile fixes that the repository no longer has is reported
 * with how to take the one its tag or branch is at now. One the manifest
 * names is not.
 */
TEST_F(GitDependencyFetchTest, SaysHowToReplaceACommitTheLockfileFixes)
{
    const std::string lost(40, '1');
    const auto failureOf = [&](const GitSource& source) {
        return obtain(source, fixing(source, lost)).error_or(SourceNotObtained{});
    };
    const auto hintFor = [](const std::string& ref) {
        return "hint: to use the commit " + ref + " is at now, run 'scrap update lib'\n";
    };

    const SourceNotObtained branch = failureOf(at(GitPointKind::Branch, "main"));
    EXPECT_EQ(branch.reason, "the repository has no commit " + lost + ", which scrap.lock fixes");
    EXPECT_EQ(branch.hint, hintFor("branch 'main'"));
    EXPECT_EQ(failureOf(at(GitPointKind::Tag, "v1")).hint, hintFor("tag 'v1'"));
    EXPECT_EQ(failureOf(at(GitPointKind::DefaultBranch, "")).hint, hintFor("the default branch"));

    const GitSource main = at(GitPointKind::Branch, "main");
    const SourceNotObtained another = obtain(main, fixing(main, lost), { .updating = { "a", "b" } }).error_or(SourceNotObtained{});
    EXPECT_EQ(another.hint, "hint: to use the commit branch 'main' is at now, run 'scrap update a b lib'\n");

    const SourceNotObtained named = failureOf(at(GitPointKind::Commit, lost));
    EXPECT_EQ(named.reason, "the repository has no commit " + lost);
    EXPECT_EQ(named.hint, "hint: check that the repository still has the commit the dependency names\n");
}

/**
 * A commit of a submodule that its repository lacks is told of the submodule,
 * though the lockfile fixes the commit that has it.
 */
TEST_F(GitDependencyFetchTest, TellsALostCommitOfASubmoduleFromTheOneTheLockfileFixes)
{
    const std::string lost(40, '1');
    const GitTestRepository outer = makeRepository("outer");
    outer.write(".gitmodules", "[submodule \"part\"]\n\tpath = part\n\turl = ../repository\n");
    outer.git("add .gitmodules");
    outer.git("update-index --add --cacheinfo 160000," + lost + ",part");
    outer.git("commit -q -m part");
    const GitSource branch{ .repository = outer.url(), .point = GitPointKind::Branch, .pointName = "main" };

    const SourceNotObtained failure = obtain(branch, fixing(branch, outer.git("rev-parse HEAD"))).error_or(SourceNotObtained{});

    EXPECT_TRUE(failure.reason.contains("its submodule from '")) << failure.reason;
    EXPECT_FALSE(failure.reason.contains("scrap.lock")) << failure.reason;
}

/**
 * A repository that cannot be reached, and a name it does not have, say so.
 */
TEST_F(GitDependencyFetchTest, SaysWhyACommitCannotBeObtained)
{
    EXPECT_EQ(commitOf(at(GitPointKind::Tag, "v2")), "the repository has no tag 'v2'");
    EXPECT_EQ(commitOf(at(GitPointKind::Commit, std::string(40, '1'))), "the repository has no commit " + std::string(40, '1'));

    const auto nowhere = obtain(GitSource{ .repository = "file:///nowhere", .point = GitPointKind::DefaultBranch, .pointName = {} });
    ASSERT_FALSE(nowhere.has_value());
    EXPECT_EQ(nowhere.error().step, ObtainStep::Fetch);
    EXPECT_TRUE(nowhere.error().note.contains("nowhere")) << nowhere.error().note;

    const auto homeless = sourceObtainersFor(RuntimeEnvironment{}, {}, {}).commit({}, at(GitPointKind::Tag, "v1"));
    ASSERT_FALSE(homeless.has_value());
    EXPECT_EQ(homeless.error().step, ObtainStep::Store);
}
