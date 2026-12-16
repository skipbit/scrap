#include "command/UrlStoreText.h"

#include "archive/Archive.h"
#include "store/UrlStore.h"

#include <gtest/gtest.h>

#include <optional>

using namespace scrap::Command;
using scrap::Archive::NotUnpacked;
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
