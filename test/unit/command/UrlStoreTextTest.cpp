#include "command/UrlStoreText.h"

#include "archive/Archive.h"
#include "fetch/UrlFetch.h"
#include "project/DependencyGraph.h"
#include "store/UrlStore.h"

#include <gtest/gtest.h>

#include <optional>
#include <system_error>

using namespace scrap::Command;
using scrap::Archive::NotUnpacked;
using scrap::Fetch::CannotWriteDestination;
using scrap::Fetch::UnexpectedStatus;
using scrap::Project::ObtainStep;
using scrap::Store::StoreNotWritable;
using scrap::Store::UrlHashMismatch;
using scrap::Store::UrlNotFetched;
using scrap::Store::UrlNotUnpacked;

TEST(UrlStoreTextTest, PointsAtASmallerArchiveWhenTheArchiveUnpacksPastTheLimit)
{
    const auto described = describeStoreFailure(UrlNotUnpacked{
        .url = "https://example.com/big.tar.xz",
        .failure = NotUnpacked{ .reason = "the archive holds more than 34359738368 bytes once unpacked", .code = {}, .sizeLimit = 34359738368 } });

    EXPECT_EQ(described.reason, "the archive holds more than 34359738368 bytes once unpacked");
    EXPECT_EQ(described.hint, "hint: point url at an archive that unpacks to 34359738368 bytes or less\n");
}

TEST(UrlStoreTextTest, PointsAtATarArchiveWhenTheArchiveCannotBeRead)
{
    const auto described = describeStoreFailure(UrlNotUnpacked{
        .url = "https://example.com/plain.zip", .failure = NotUnpacked{ .reason = "the archive is neither an xz nor a gzip file", .code = {}, .sizeLimit = std::nullopt } });

    EXPECT_EQ(described.reason, "the archive is neither an xz nor a gzip file");
    EXPECT_EQ(described.hint, "hint: point url at a .tar.xz or .tar.gz archive\n");
}

TEST(UrlStoreTextTest, BlamesTheStoreForWhatThisMachineRefused)
{
    const std::error_code full = std::make_error_code(std::errc::no_space_on_device);

    EXPECT_EQ(describeStoreFailure(StoreNotWritable{ .path = "/home/u/.scrap/sources/url", .code = full }).step, ObtainStep::Store);
    EXPECT_EQ(describeStoreFailure(UrlNotFetched{ .error = CannotWriteDestination{ .path = "/home/u/.scrap/sources/.work/url-1/archive", .code = full } }).step, ObtainStep::Store);
    EXPECT_EQ(describeStoreFailure(UrlNotUnpacked{ .url = "https://example.com/a.tar.gz", .failure = NotUnpacked{ .reason = "cannot write", .code = full, .sizeLimit = std::nullopt } }).step, ObtainStep::Store);
}

TEST(UrlStoreTextTest, BlamesTheFetchForWhatTheUrlServed)
{
    EXPECT_EQ(describeStoreFailure(UrlNotFetched{ .error = UnexpectedStatus{} }).step, ObtainStep::Fetch);
    EXPECT_EQ(describeStoreFailure(UrlHashMismatch{ .url = "https://example.com/a.tar.gz", .expected = "a", .actual = "b" }).step, ObtainStep::Fetch);
    EXPECT_EQ(describeStoreFailure(UrlNotUnpacked{ .url = "https://example.com/a.tar.gz", .failure = NotUnpacked{ .reason = "the archive is corrupt", .code = {}, .sizeLimit = std::nullopt } }).step, ObtainStep::Fetch);
}

TEST(UrlStoreTextTest, AsksForOneFileSystemBelowTheSourcesDirectory)
{
    const auto described = describeStoreFailure(StoreNotWritable{ .path = "/home/u/.scrap/sources/url/a", .code = std::make_error_code(std::errc::cross_device_link) });

    EXPECT_EQ(described.hint, "hint: keep everything below the sources directory of SCRAP_HOME on one file system\n");
}
