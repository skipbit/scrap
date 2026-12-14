#include "command/DependencyFetch.h"

#include "command/RuntimeEnvironment.h"
#include "digest/Sha256.h"
#include "fetch/FetchErrorText.h"
#include "fetch/UrlFetch.h"
#include "project/DependencyGraph.h"
#include "project/Manifest.h"
#include "support/HttpTestServer.h"
#include "support/StoredGz.h"
#include "support/TarArchiveBuilder.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace scrap::Project;
using scrap::Command::archiveObtainerFor;
using scrap::Command::RuntimeEnvironment;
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
    return DependencyRequest{ .name = "lib", .requiredBy = "app", .path = {}, .url = url };
}

/**
 * What obtaining lib from @p server at /lib.tar.gz with @p sha256 gives, and
 * what it writes on standard error.
 */
std::pair<std::expected<UnpackedArchive, ArchiveNotObtained>, std::string> obtainLib(const RuntimeEnvironment& env,
                                                                                     const HttpTestServer& server,
                                                                                     std::optional<std::string> sha256)
{
    const std::string url = server.url("/lib.tar.gz");
    testing::internal::CaptureStderr();
    auto obtained = archiveObtainerFor(env)(libFrom(url), UrlSource{ .url = url, .sha256 = std::move(sha256) });
    return { std::move(obtained), testing::internal::GetCapturedStderr() };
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
    EXPECT_EQ(obtained.error().reason, "SCRAP_HOME and HOME are both unset, so there is nowhere to keep it");
    EXPECT_TRUE(server.requestLines().empty());
}
