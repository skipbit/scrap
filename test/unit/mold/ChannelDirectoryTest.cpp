#include "mold/ChannelDirectory.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <vector>

namespace scrap::Mold {

TEST(ChannelDirectoryTest, PlaceOf_NamesTheDirectoriesOfAMold)
{
    const MoldPlace place = placeOf("/channel/fmt/11.1.4+1/mold.toml");

    EXPECT_EQ(place.channel, std::filesystem::path{ "/channel" });
    EXPECT_EQ(place.package, "fmt");
    EXPECT_EQ(place.version, "11.1.4+1");
}

TEST(ChannelDirectoryTest, MoldFilesIn_ListsVersionDirectoriesInOrder)
{
    const TestSupport::TempDirectory channel{ "scrap_channel" };
    channel.makeDirectory("zlib/1.3");
    channel.makeDirectory("fmt/2.0");
    channel.makeDirectory("fmt/1.0");
    channel.makeDirectory(".git/objects");
    channel.makeDirectory("fmt/.cache");
    channel.writeFile("README.md", "");
    channel.writeFile("fmt/notes.txt", "");

    const auto files = moldFilesIn(channel.path());

    ASSERT_TRUE(files.has_value());
    EXPECT_EQ(*files, (std::vector<std::filesystem::path>{ channel.path() / "fmt/1.0/mold.toml", channel.path() / "fmt/2.0/mold.toml", channel.path() / "zlib/1.3/mold.toml" }));
}

TEST(ChannelDirectoryTest, HasPackage_AsksForAMold)
{
    const TestSupport::TempDirectory channel{ "scrap_channel" };
    channel.writeFile("fmt/1.0/mold.toml", "");
    channel.makeDirectory("empty/1.0");

    EXPECT_TRUE(hasPackage(channel.path(), "fmt"));
    EXPECT_FALSE(hasPackage(channel.path(), "empty"));
    EXPECT_FALSE(hasPackage(channel.path(), "missing"));
}

}  // namespace scrap::Mold
