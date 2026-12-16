#include "install/IngotUnpack.h"

#include "support/StoredXz.h"
#include "support/TarArchiveBuilder.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

using scrap::Install::unpack;
using scrap::TestSupport::storedXz;
using scrap::TestSupport::TempDirectory;
using scrap::TestTar::endMarker;
using scrap::TestTar::fileEntry;

namespace {

std::string helloTar()
{
    return fileEntry("hello.txt", "hello\n") + endMarker();
}

}  // anonymous namespace

TEST(IngotUnpackTest, UnpacksAnIngotOfExactlyTheSizeLimit)
{
    const TempDirectory temp;
    const auto ingot = temp.writeFile("ingot.tar.xz", storedXz(helloTar()));
    const auto into = temp.makeDirectory("into");

    ASSERT_TRUE(unpack(ingot, into, helloTar().size()).has_value());

    EXPECT_EQ(temp.readFile(into / "hello.txt"), "hello\n");
}

TEST(IngotUnpackTest, ReportsAnIngotPastTheSizeLimit)
{
    const TempDirectory temp;
    const auto ingot = temp.writeFile("ingot.tar.xz", storedXz(helloTar()));
    const auto into = temp.makeDirectory("into");
    const std::uint64_t limit = helloTar().size() - 1;

    const auto unpacked = unpack(ingot, into, limit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().reason, "the ingot holds more than " + std::to_string(limit) + " bytes once unpacked");
    EXPECT_FALSE(unpacked.error().code);
}
