#include "store/UrlStore.h"

#include "digest/Sha256.h"
#include "support/HttpTestServer.h"
#include "support/StoredGz.h"
#include "support/TarArchiveBuilder.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <variant>

using scrap::Store::dependencyRoot;
using scrap::Store::obtainUrl;
using scrap::Store::UrlHashMismatch;
using scrap::Store::UrlNotFetched;
using scrap::Store::UrlNotUnpacked;
using scrap::Store::UrlStoreRequest;
using scrap::TestSupport::answerWith;
using scrap::TestSupport::HttpTestServer;
using scrap::TestSupport::storedGz;
using scrap::TestSupport::TempDirectory;
using scrap::TestTar::directoryEntry;
using scrap::TestTar::endMarker;
using scrap::TestTar::fileEntry;

namespace {

std::string sha256Of(const std::string_view bytes)
{
    scrap::Digest::Sha256 digest;
    digest.update(bytes);
    return digest.hexDigest();
}

const std::string Archive = storedGz(directoryEntry("lib-1.0/") + fileEntry("lib-1.0/lib.h", "int f();\n") + endMarker());

UrlStoreRequest requestFor(const TempDirectory& home, const HttpTestServer& server, std::optional<std::string> sha256)
{
    return { .scrapHome = home.path(), .url = server.url("/lib.tar.gz"), .sha256 = std::move(sha256), .certificateBundle = std::nullopt };
}

bool isEmptyOrMissing(const std::filesystem::path& directory)
{
    return ! std::filesystem::exists(directory) || std::filesystem::is_empty(directory);
}

}  // anonymous namespace

TEST(UrlStoreTest, FetchesAndUnpacksAnArchiveWhoseHashIsGiven)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });

    const auto stored = obtainUrl(requestFor(home, server, sha256Of(Archive)));

    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->sha256, sha256Of(Archive));
    EXPECT_EQ(stored->directory, home.path() / "sources" / "url" / sha256Of(Archive));
    EXPECT_EQ(home.readFile(stored->directory / "lib-1.0" / "lib.h"), "int f();\n");
}

TEST(UrlStoreTest, LearnsTheHashOfAnArchiveWhenNoneIsGiven)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });

    const auto stored = obtainUrl(requestFor(home, server, std::nullopt));

    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->sha256, sha256Of(Archive));
    EXPECT_EQ(home.readFile(stored->directory / "lib-1.0" / "lib.h"), "int f();\n");
}

TEST(UrlStoreTest, UsesWhatItHoldsWithoutFetchingWhenTheHashIsGiven)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });
    ASSERT_TRUE(obtainUrl(requestFor(home, server, sha256Of(Archive))).has_value());

    const auto stored = obtainUrl(requestFor(home, server, sha256Of(Archive)));

    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(server.requestLines().size(), 1U);
}

TEST(UrlStoreTest, WritesNothingToUseWhatItHoldsWhenTheHashIsGiven)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });
    ASSERT_TRUE(obtainUrl(requestFor(home, server, sha256Of(Archive))).has_value());
    const std::filesystem::path sources = home.path() / "sources";
    const std::array<std::filesystem::path, 4> held = { sources, sources / "url", sources / ".work", sources / "url" / (sha256Of(Archive) + ".lock") };
    const auto setAll = [&held](const std::filesystem::perms perms) {
        bool done = true;
        for (const auto& path : held) {
            std::error_code ec;
            std::filesystem::permissions(path, perms, ec);
            done = done && ! ec;
        }
        return done;
    };
    ASSERT_TRUE(setAll(std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec));
    // A user who writes there anyway, root among them, cannot observe the
    // failure; the fixture is restored before skipping so it can be removed.
    std::error_code ec;
    if (std::filesystem::create_directory(sources / "url" / "probe", ec)) {
        setAll(std::filesystem::perms::owner_all);
        GTEST_SKIP() << "this user writes to a directory with no write permission";
    }

    const auto stored = obtainUrl(requestFor(home, server, sha256Of(Archive)));

    setAll(std::filesystem::perms::owner_all);
    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(stored->directory, home.path() / "sources" / "url" / sha256Of(Archive));
    EXPECT_EQ(server.requestLines().size(), 1U);
}

TEST(UrlStoreTest, KeepsWhatItHoldsWhenFetchingToLearnTheHash)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });
    const auto first = obtainUrl(requestFor(home, server, std::nullopt));
    ASSERT_TRUE(first.has_value());
    const auto placedAt = std::filesystem::last_write_time(first->directory);

    const auto second = obtainUrl(requestFor(home, server, std::nullopt));

    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(server.requestLines().size(), 2U);
    EXPECT_EQ(second->directory, first->directory);
    EXPECT_EQ(std::filesystem::last_write_time(second->directory), placedAt);
}

TEST(UrlStoreTest, RefusesAnArchiveWhoseHashDiffers)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });
    const std::string expected(64, '0');

    const auto stored = obtainUrl(requestFor(home, server, expected));

    ASSERT_FALSE(stored.has_value());
    const auto* mismatch = std::get_if<UrlHashMismatch>(&stored.error());
    ASSERT_NE(mismatch, nullptr);
    EXPECT_EQ(mismatch->url, server.url("/lib.tar.gz"));
    EXPECT_EQ(mismatch->expected, expected);
    EXPECT_EQ(mismatch->actual, sha256Of(Archive));
    EXPECT_FALSE(std::filesystem::exists(home.path() / "sources" / "url" / expected));
}

TEST(UrlStoreTest, ReportsAnArchiveThatCannotBeUnpacked)
{
    const TempDirectory home;
    const std::string notAnArchive = "not an archive";
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(notAnArchive) } });

    const auto stored = obtainUrl(requestFor(home, server, std::nullopt));

    ASSERT_FALSE(stored.has_value());
    const auto* notUnpacked = std::get_if<UrlNotUnpacked>(&stored.error());
    ASSERT_NE(notUnpacked, nullptr);
    EXPECT_EQ(notUnpacked->failure.reason, "the archive is neither an xz nor a gzip file");
    EXPECT_FALSE(std::filesystem::exists(home.path() / "sources" / "url" / sha256Of(notAnArchive)));
}

TEST(UrlStoreTest, ReportsAnArchiveThatCannotBeFetched)
{
    const TempDirectory home;
    const HttpTestServer server({});

    const auto stored = obtainUrl(requestFor(home, server, sha256Of(Archive)));

    ASSERT_FALSE(stored.has_value());
    EXPECT_TRUE(std::holds_alternative<UrlNotFetched>(stored.error()));
    EXPECT_FALSE(std::filesystem::exists(home.path() / "sources" / "url" / sha256Of(Archive)));
}

TEST(UrlStoreTest, LeavesNoWorkBehind)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });

    ASSERT_TRUE(obtainUrl(requestFor(home, server, std::nullopt)).has_value());
    ASSERT_FALSE(obtainUrl(requestFor(home, server, std::string(64, '0'))).has_value());

    EXPECT_TRUE(isEmptyOrMissing(home.path() / "sources" / ".work"));
}

TEST(UrlStoreTest, ReclaimsWorkADayOldWhenItHoldsTheArchive)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });
    ASSERT_TRUE(obtainUrl(requestFor(home, server, sha256Of(Archive))).has_value());
    const std::filesystem::path stopped = home.path() / "sources" / ".work" / "url-1-0";
    const std::filesystem::path running = home.path() / "sources" / ".work" / "url-2-0";
    std::filesystem::create_directory(stopped);
    std::filesystem::create_directory(running);
    std::filesystem::last_write_time(stopped, std::filesystem::file_time_type::clock::now() - std::chrono::hours{ 25 });

    const auto stored = obtainUrl(requestFor(home, server, sha256Of(Archive)));

    ASSERT_TRUE(stored.has_value());
    EXPECT_EQ(server.requestLines().size(), 1U);
    EXPECT_FALSE(std::filesystem::exists(stopped));
    EXPECT_TRUE(std::filesystem::exists(running));
}

TEST(UrlStoreTest, FetchesOnceForTwoThatAskAtOnce)
{
    const TempDirectory home;
    const HttpTestServer server({ { "/lib.tar.gz", answerWith(Archive) } });
    const UrlStoreRequest request = requestFor(home, server, sha256Of(Archive));
    bool firstObtained = false;
    bool secondObtained = false;

    std::thread first([&request, &firstObtained] {
        firstObtained = obtainUrl(request).has_value();
    });
    std::thread second([&request, &secondObtained] {
        secondObtained = obtainUrl(request).has_value();
    });
    first.join();
    second.join();

    EXPECT_TRUE(firstObtained);
    EXPECT_TRUE(secondObtained);
    EXPECT_EQ(server.requestLines().size(), 1U);
}

TEST(DependencyRootTest, IsTheOneDirectoryHeld)
{
    const TempDirectory unpacked;
    unpacked.makeDirectory("lib-1.0");

    EXPECT_EQ(dependencyRoot(unpacked.path()), unpacked.path() / "lib-1.0");
}

TEST(DependencyRootTest, IsTheDirectoryItselfWhenItHoldsMore)
{
    const TempDirectory unpacked;
    unpacked.makeDirectory("lib-1.0");
    unpacked.writeFile("README", "x");

    EXPECT_EQ(dependencyRoot(unpacked.path()), unpacked.path());
}

TEST(DependencyRootTest, IsTheDirectoryItselfWhenItHoldsOneFile)
{
    const TempDirectory unpacked;
    unpacked.writeFile("lib.h", "x");

    EXPECT_EQ(dependencyRoot(unpacked.path()), unpacked.path());
}

TEST(DependencyRootTest, IsTheDirectoryItselfWhenItHoldsOneLink)
{
    const TempDirectory unpacked;
    const TempDirectory elsewhere;
    std::filesystem::create_directory_symlink(elsewhere.path(), unpacked.path() / "lib-1.0");

    EXPECT_EQ(dependencyRoot(unpacked.path()), unpacked.path());
}

TEST(DependencyRootTest, IsTheDirectoryItselfWhenItIsEmpty)
{
    const TempDirectory unpacked;

    EXPECT_EQ(dependencyRoot(unpacked.path()), unpacked.path());
}
