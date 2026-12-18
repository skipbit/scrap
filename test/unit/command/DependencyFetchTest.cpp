#include "command/DependencyFetch.h"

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
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace scrap::Project;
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
                                                                                    const Lockfile& lockfile = {})
{
    const std::string url = server.url("/lib.tar.gz");
    testing::internal::CaptureStderr();
    auto obtained = sourceObtainersFor(env, lockfile).archive(libFrom(url), UrlSource{ .url = url, .sha256 = std::move(sha256) });
    return { std::move(obtained), testing::internal::GetCapturedStderr() };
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
    [[nodiscard]] std::expected<StoredCommit, SourceNotObtained> obtain(const GitSource& source, const Lockfile& lockfile = {}) const
    {
        RuntimeEnvironment env;
        env.scrapHome = _temp.path() / "scrap";
        env.systemSearchPaths = directoriesOfPath();
        return sourceObtainersFor(env, lockfile).commit(DependencyRequest{ .name = "lib", .requiredBy = "app", .path = {}, .remote = source }, source);
    }

    /// The commit obtained from @p source, or the reason there is none.
    [[nodiscard]] std::string commitOf(const GitSource& source, const Lockfile& lockfile = {}) const
    {
        const auto obtained = obtain(source, lockfile);
        return obtained.has_value() ? obtained->commit : obtained.error().reason;
    }

    /// A lockfile that fixes lib from @p source at @p commit.
    static Lockfile fixing(const GitSource& source, const std::string& commit)
    {
        return Lockfile{ .dependencies = { LockedDependency{ .name = "lib", .source = LockedGit{ .source = source, .commit = commit } } } };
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

    const auto homeless = sourceObtainersFor(RuntimeEnvironment{}, {}).commit({}, at(GitPointKind::Tag, "v1"));
    ASSERT_FALSE(homeless.has_value());
    EXPECT_EQ(homeless.error().step, ObtainStep::Store);
}
