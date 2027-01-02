#include "mold/MoldCheck.h"

#include "project/ManifestError.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

namespace scrap::Mold {

namespace {

class MoldCheckTest : public ::testing::Test {
protected:
    /**
     * Write a mold of @p name @p version, with @p more after what it must
     * state, in @p directory of the channel.
     */
    std::filesystem::path writeMold(const std::string& directory, const std::string& name, const std::string& version, const std::string& more = {}) const
    {
        return _channel.writeFile(directory + "/mold.toml",
                                  "name = \"" + name + "\"\nversion = \"" + version + "\"\nlicense = \"MIT\"\nurl = \"https://example.com/a.tar.gz\"\nsha256 = \"" + std::string(64, 'a') + "\"\nheaders = [\"a.h\"]\n" + more);
    }

    /**
     * Each error of @p result, as the file below the channel and its key.
     */
    [[nodiscard]] std::vector<std::string> foundIn(const MoldCheckResult& result) const
    {
        std::vector<std::string> found;
        for (const Project::ManifestError& error : result.errors) {
            found.push_back(error.file.lexically_relative(_channel.path()).string() + ": " + error.key);
        }
        return found;
    }

    TestSupport::TempDirectory _channel{ "scrap_mold_check" };
};

}  // namespace

TEST_F(MoldCheckTest, CheckChannel_PassesMoldsThatDependOnEachOther)
{
    writeMold("fmt/11.1.4", "fmt", "11.1.4");
    writeMold("fmt/11.1.4+1", "fmt", "11.1.4", "revision = 1\n");
    writeMold("spdlog/1.15.0", "spdlog", "1.15.0", "[dependencies]\nfmt = \"11.1\"\n");
    _channel.writeFile("README.md", "");
    _channel.writeFile(".git/objects/mold.toml", "");

    const MoldCheckResult result = checkChannel(_channel.path());

    EXPECT_EQ(result.checked, 3U);
    EXPECT_EQ(foundIn(result), std::vector<std::string>{});
}

TEST_F(MoldCheckTest, CheckChannel_GoesOnAfterAMoldWithErrors)
{
    writeMold("a/1.0", "a", "1.0", "nosuch = 1\n");
    _channel.writeFile("b/1.0/mold.toml", "= broken");
    _channel.makeDirectory("c/1.0");
    writeMold("d/1.0", "d", "1.0", "other = 1\n");

    const MoldCheckResult result = checkChannel(_channel.path());

    EXPECT_EQ(result.checked, 4U);
    EXPECT_EQ(foundIn(result), (std::vector<std::string>{ "a/1.0/mold.toml: nosuch", "b/1.0/mold.toml: ", "c/1.0/mold.toml: ", "d/1.0/mold.toml: other" }));
}

TEST_F(MoldCheckTest, CheckChannel_ReportsAChannelWithoutMolds)
{
    _channel.makeDirectory("fmt");

    const MoldCheckResult result = checkChannel(_channel.path());

    EXPECT_EQ(result.checked, 0U);
    EXPECT_EQ(result.errors.size(), 1U);
}

TEST_F(MoldCheckTest, CheckMold_ReportsADirectoryOfAnotherNameOrVersion)
{
    EXPECT_EQ(foundIn(checkMold(writeMold("fmt/11.1.4", "fmtlib", "11.1"))), (std::vector<std::string>{ "fmt/11.1.4/mold.toml: name", "fmt/11.1.4/mold.toml: version" }));
    EXPECT_EQ(foundIn(checkMold(writeMold("fmt/2.0", "fmt", "2.0", "revision = 1\n"))), (std::vector<std::string>{ "fmt/2.0/mold.toml: version" }));
    EXPECT_EQ(foundIn(checkMold(writeMold("fmt/3.0+1", "fmt", "3.0"))), (std::vector<std::string>{ "fmt/3.0+1/mold.toml: version" }));
}

TEST_F(MoldCheckTest, CheckMold_LeavesTheDirectoryOfAnUnreadRevisionUnchecked)
{
    EXPECT_EQ(foundIn(checkMold(writeMold("fmt/1.0+1", "fmt", "1.0", "revision = \"x\"\n"))), (std::vector<std::string>{ "fmt/1.0+1/mold.toml: revision" }));
}

TEST_F(MoldCheckTest, CheckMold_LooksForDependenciesInItsChannel)
{
    writeMold("fmt/11.1.4", "fmt", "11.1.4");
    _channel.makeDirectory("empty/1.0");

    const MoldCheckResult result = checkMold(writeMold("spdlog/1.15.0", "spdlog", "1.15.0", "[dependencies]\nempty = \"1\"\nfmt = \"11.1\"\nzlib = \"1.3\"\n"));

    EXPECT_EQ(result.checked, 1U);
    EXPECT_EQ(foundIn(result), (std::vector<std::string>{ "spdlog/1.15.0/mold.toml: dependencies.empty", "spdlog/1.15.0/mold.toml: dependencies.zlib" }));
    ASSERT_FALSE(result.errors.empty());
    ASSERT_TRUE(result.errors.back().position.has_value());
    EXPECT_EQ(result.errors.back().position->line, 10U);
}

TEST_F(MoldCheckTest, CheckMold_ListsErrorsInTheOrderOfTheirLines)
{
    const MoldCheckResult result = checkMold(writeMold("a/1.0", "a", "1.0", "zzz = 1\naaa = 1\n"));

    EXPECT_EQ(foundIn(result), (std::vector<std::string>{ "a/1.0/mold.toml: zzz", "a/1.0/mold.toml: aaa" }));
}

TEST_F(MoldCheckTest, CheckMold_ChecksNothingElse)
{
    const MoldCheckResult other = checkMold(_channel.writeFile("README.md", ""));
    const MoldCheckResult missing = checkMold(_channel.path() / "nosuch");

    EXPECT_EQ(other.checked, 0U);
    ASSERT_EQ(other.errors.size(), 1U);
    EXPECT_TRUE(other.errors.front().message.starts_with("is not a mold"));
    EXPECT_EQ(missing.checked, 0U);
    ASSERT_EQ(missing.errors.size(), 1U);
    EXPECT_EQ(missing.errors.front().message, "does not exist");
}

}  // namespace scrap::Mold
