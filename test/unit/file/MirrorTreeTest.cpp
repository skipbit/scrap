#include "file/MirrorTree.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <system_error>

using scrap::File::mirrorTree;
using scrap::TestSupport::TempDirectory;

/**
 * Files are added, replaced and removed until both trees hold the same ones.
 */
TEST(MirrorTreeTest, MakesTheFilesThoseOfTheOtherTree)
{
    const TempDirectory temp;
    temp.writeFile("from/a/added", "1");
    temp.writeFile("from/changed", "2");
    temp.writeFile("from/becomes-a-directory/file", "3");
    temp.writeFile("from/becomes-a-file", "4");
    temp.writeFile("to/changed", "0");
    temp.writeFile("to/gone/file", "0");
    temp.writeFile("to/becomes-a-directory", "0");
    temp.writeFile("to/becomes-a-file/file", "0");

    ASSERT_EQ(mirrorTree(temp.path() / "from", temp.path() / "to"), std::error_code{});

    EXPECT_EQ(temp.readFile("to/a/added"), "1");
    EXPECT_EQ(temp.readFile("to/changed"), "2");
    EXPECT_EQ(temp.readFile("to/becomes-a-directory/file"), "3");
    EXPECT_EQ(temp.readFile("to/becomes-a-file"), "4");
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "to/gone/file"));
}

/**
 * A file of the same bytes keeps its time, whatever the time of the other,
 * and one of other bytes is replaced even when both have the same time.
 */
TEST(MirrorTreeTest, TellsFilesApartByTheirBytes)
{
    const TempDirectory temp;
    const auto same = temp.writeFile("to/same", "x");
    const auto differs = temp.writeFile("to/differs", "x");
    const auto time = std::filesystem::last_write_time(same) - std::chrono::hours{ 1 };
    std::filesystem::last_write_time(same, time);
    std::filesystem::last_write_time(differs, time);
    temp.writeFile("from/same", "x");
    std::filesystem::last_write_time(temp.writeFile("from/differs", "y"), time);

    ASSERT_EQ(mirrorTree(temp.path() / "from", temp.path() / "to"), std::error_code{});

    EXPECT_EQ(std::filesystem::last_write_time(same), time);
    EXPECT_EQ(temp.readFile(differs), "y");
    EXPECT_NE(std::filesystem::last_write_time(differs), time);
}

/**
 * A link is copied as a link, and replaced when it names another file.
 */
TEST(MirrorTreeTest, CopiesALinkAsALink)
{
    const TempDirectory temp;
    temp.writeFile("from/file.1", "x");
    std::filesystem::create_symlink("file.1", temp.path() / "from/file");
    temp.makeDirectory("to");
    std::filesystem::create_symlink("file.0", temp.path() / "to/file");

    ASSERT_EQ(mirrorTree(temp.path() / "from", temp.path() / "to"), std::error_code{});

    EXPECT_EQ(std::filesystem::read_symlink(temp.path() / "to/file"), "file.1");
}

/**
 * A tree that is not there yet is made.
 */
TEST(MirrorTreeTest, MakesATreeThatIsNotThere)
{
    const TempDirectory temp;
    temp.writeFile("from/file", "x");

    ASSERT_EQ(mirrorTree(temp.path() / "from", temp.path() / "to"), std::error_code{});

    EXPECT_EQ(temp.readFile("to/file"), "x");
}
