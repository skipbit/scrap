#include "gz/GzFile.h"

#include "support/StoredGz.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

using scrap::Gz::CannotReadFile;
using scrap::Gz::ConsumerStopped;
using scrap::Gz::CorruptData;
using scrap::Gz::decodeFile;
using scrap::Gz::NotAGzipFile;
using scrap::Gz::TruncatedData;
using scrap::TestSupport::storedGz;
using scrap::TestSupport::TempDirectory;

namespace {

// Written by gzip -n: "hello, gz\n".
constexpr std::string_view OneMember = "1f8b0800000000000003cb48cdc9c9d75148afe202000f0e20d90a000000";

// Two gzip files one after the other: "hello, gz\n" and "second\n".
constexpr std::string_view TwoMembers = "1f8b0800000000000003cb48cdc9c9d75148afe202000f0e20d90a000000"
                                        "1f8b08000000000000032b4e4dcecf4be102007ec00f0607000000";

std::string bytesFromHex(std::string_view hex)
{
    std::string bytes;
    for (std::size_t start = 0; start < hex.size(); start += 2) {
        bytes.push_back(static_cast<char>(std::stoi(std::string{ hex.substr(start, 2) }, nullptr, 16)));
    }
    return bytes;
}

class GzFileTest : public ::testing::Test {
protected:
    [[nodiscard]] std::filesystem::path fileWith(std::string_view content) const
    {
        return _directory.writeFile("file.gz", content);
    }

    TempDirectory _directory;
};

auto collectInto(std::string& decoded)
{
    return [&decoded](std::string_view piece) {
        decoded.append(piece);
        return true;
    };
}

}  // anonymous namespace

TEST_F(GzFileTest, DecodesAFile)
{
    std::string decoded;

    const auto result = decodeFile(fileWith(bytesFromHex(OneMember)), collectInto(decoded));

    EXPECT_TRUE(result.has_value());
    EXPECT_EQ(decoded, "hello, gz\n");
}

TEST_F(GzFileTest, DecodesAFileLargerThanOnePiece)
{
    std::string content(3'000'000, '\0');
    for (std::size_t position = 0; position < content.size(); ++position) {
        content[position] = static_cast<char>('a' + (position % 26));
    }
    std::string decoded;
    std::size_t pieces = 0;

    const auto result = decodeFile(fileWith(storedGz(content)), [&](std::string_view piece) {
        decoded.append(piece);
        ++pieces;
        return true;
    });

    EXPECT_TRUE(result.has_value());
    EXPECT_EQ(decoded, content);
    EXPECT_GT(pieces, 1U);
}

TEST_F(GzFileTest, DecodesMembersOneAfterTheOther)
{
    std::string decoded;

    const auto result = decodeFile(fileWith(bytesFromHex(TwoMembers)), collectInto(decoded));

    EXPECT_TRUE(result.has_value());
    EXPECT_EQ(decoded, "hello, gz\nsecond\n");
}

TEST_F(GzFileTest, ReportsAMissingFile)
{
    std::string decoded;

    const auto result = decodeFile(_directory.path() / "missing.gz", collectInto(decoded));

    ASSERT_FALSE(result.has_value());
    ASSERT_TRUE(std::holds_alternative<CannotReadFile>(result.error()));
    EXPECT_EQ(std::get<CannotReadFile>(result.error()).code, std::make_error_code(std::errc::no_such_file_or_directory));
}

TEST_F(GzFileTest, ReportsAFileThatIsNotGzip)
{
    std::string decoded;

    const auto result = decodeFile(fileWith("this is plain text, not a gzip file\n"), collectInto(decoded));

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<NotAGzipFile>(result.error()));
}

TEST_F(GzFileTest, ReportsAnEmptyFileAsTruncated)
{
    std::string decoded;

    const auto result = decodeFile(fileWith(""), collectInto(decoded));

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<TruncatedData>(result.error()));
}

TEST_F(GzFileTest, ReportsAFileOfTheFirstByteOfTheHeaderAsTruncated)
{
    std::string decoded;

    const auto result = decodeFile(fileWith(bytesFromHex(OneMember).substr(0, 1)), collectInto(decoded));

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<TruncatedData>(result.error()));
}

TEST_F(GzFileTest, ReportsATruncatedFile)
{
    std::string content = bytesFromHex(OneMember);
    content.resize(content.size() - 1);
    std::string decoded;

    const auto result = decodeFile(fileWith(content), collectInto(decoded));

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<TruncatedData>(result.error()));
}

TEST_F(GzFileTest, ReportsDataThatFailsItsIntegrityCheck)
{
    std::string content = bytesFromHex(OneMember);
    // The last eight bytes are the CRC-32 and the size of the content.
    ++content[content.size() - 8];
    std::string decoded;

    const auto result = decodeFile(fileWith(content), collectInto(decoded));

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<CorruptData>(result.error()));
}

TEST_F(GzFileTest, ReportsBytesAfterTheLastMemberThatAreNotGzip)
{
    std::string decoded;

    const auto result = decodeFile(fileWith(bytesFromHex(OneMember) + "trailing"), collectInto(decoded));

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<CorruptData>(result.error()));
}

TEST_F(GzFileTest, LeavesZerosAfterTheLastMemberAlone)
{
    std::string decoded;

    const auto result = decodeFile(fileWith(bytesFromHex(OneMember) + std::string(512, '\0')), collectInto(decoded));

    EXPECT_TRUE(result.has_value());
    EXPECT_EQ(decoded, "hello, gz\n");
}

TEST_F(GzFileTest, ReportsBytesAfterZerosAfterTheLastMember)
{
    std::string decoded;

    const auto result = decodeFile(fileWith(bytesFromHex(OneMember) + std::string(512, '\0') + "trailing"), collectInto(decoded));

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<CorruptData>(result.error()));
}

TEST_F(GzFileTest, StopsWhenTheConsumerAsks)
{
    const auto result = decodeFile(fileWith(bytesFromHex(OneMember)), [](std::string_view) {
        return false;
    });

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<ConsumerStopped>(result.error()));
}
