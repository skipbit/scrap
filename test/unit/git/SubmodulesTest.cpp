#include "git/Submodules.h"

#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <system_error>

using namespace scrap::Git;
using scrap::TestSupport::TempDirectory;

namespace {

/// @p text with each '|' standing for the null character git ends an entry with.
std::string entries(std::string text)
{
    for (char& character : text) {
        if (character == '|') {
            character = '\0';
        }
    }
    return text;
}

}  // anonymous namespace

/**
 * The entries of other repositories are told from files and links.
 */
TEST(SubmodulesTest, FindsTheSubmodulesOfATree)
{
    const auto submodules = submodulesIn(entries("100644 blob aa\tfile|160000 commit bb\tdeps/with space\tand tab|120000 blob cc\tlink|160000 commit dd\tlast|"));

    ASSERT_EQ(submodules.size(), 2);
    EXPECT_EQ(submodules.front().path, "deps/with space\tand tab");
    EXPECT_EQ(submodules.front().commit, "bb");
    EXPECT_EQ(submodules.back().path, "last");
    EXPECT_EQ(submodules.back().commit, "dd");
    EXPECT_TRUE(submodulesIn("").empty());
}

/**
 * Settings are put together by the name of the submodule, the last value of
 * each counts, and other sections are passed over.
 */
TEST(SubmodulesTest, ReadsTheSettingsOfEachSubmodule)
{
    const auto settings = submoduleSettingsIn(entries("other.a.path\nelsewhere|submodule.a.b.path\none|submodule.a.b.url\nfirst|submodule.c.path\ntwo|submodule.a.b.url\nsecond|submodule.c.update\nnone|submodule.c.url|"));

    ASSERT_EQ(settings.size(), 2);
    EXPECT_EQ(settings.front().path, "one");
    EXPECT_EQ(settings.front().url, "second");
    EXPECT_EQ(settings.front().update, "");
    EXPECT_EQ(settings.back().path, "two");
    EXPECT_EQ(settings.back().url, "");
    EXPECT_EQ(settings.back().update, "none");
}

/**
 * A URL that starts with a dot and a slash, or two, is taken from that of
 * the parent, and any other is left as it is.
 */
TEST(SubmodulesTest, ResolvesAUrlAgainstThatOfTheParent)
{
    EXPECT_EQ(submoduleUrl("https://example.org/group/parent.git", "https://example.com/part.git"), "https://example.com/part.git");
    EXPECT_EQ(submoduleUrl("https://example.org/group/parent.git", "part"), "part");
    EXPECT_EQ(submoduleUrl("https://example.org/group/parent.git", "../part.git"), "https://example.org/group/part.git");
    EXPECT_EQ(submoduleUrl("https://example.org/group/parent.git/", "../part.git/"), "https://example.org/group/part.git");
    EXPECT_EQ(submoduleUrl("https://example.org/group/parent", "./part"), "https://example.org/group/parent/part");
    EXPECT_EQ(submoduleUrl("https://example.org/group/parent", "./../../other/part"), "https://example.org/other/part");
    EXPECT_EQ(submoduleUrl("git@example.org:group/parent.git", "../part.git"), "git@example.org:group/part.git");
    EXPECT_EQ(submoduleUrl("git@example.org:parent.git", "../part.git"), "git@example.org:part.git");
    EXPECT_EQ(submoduleUrl("git@example.org:group/parent.git", "../../other/part.git"), "git@example.org:other/part.git");
}

/**
 * A submodule goes in an empty directory that is reached without a link.
 */
TEST(SubmodulesTest, ChecksWhereASubmoduleGoes)
{
    const TempDirectory temp;
    const std::filesystem::path root = temp.makeDirectory("root");
    std::filesystem::create_directories(root / "deps/part");
    std::filesystem::create_directories(root / "full/part");
    std::filesystem::create_directories(temp.path() / "outside/part");
    std::filesystem::create_directory_symlink(temp.path() / "outside", root / "link");
    std::filesystem::create_directory_symlink(temp.path() / "outside/part", root / "last");

    EXPECT_EQ(checkSubmodulePlace(root, "deps/part"), std::error_code{});
    EXPECT_EQ(checkSubmodulePlace(root, "full"), std::errc::directory_not_empty);
    EXPECT_EQ(checkSubmodulePlace(root, "link/part"), std::errc::not_a_directory);
    EXPECT_EQ(checkSubmodulePlace(root, "last"), std::errc::not_a_directory);
    EXPECT_NE(checkSubmodulePlace(root, "absent"), std::error_code{});
}
