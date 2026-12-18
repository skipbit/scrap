#include "tar/TarErrorText.h"

#include "tar/TarExtractor.h"
#include "tar/TarReader.h"

#include <gtest/gtest.h>

#include <system_error>

using namespace scrap::Tar;

TEST(TarErrorTextTest, DescribesAnArchiveThatEndsTooSoon)
{
    const ExtractError error = ReadError{ TruncatedArchive{} };

    EXPECT_EQ(describeExtractError(error), "the archive ends too soon");
    EXPECT_FALSE(systemFailureOf(error));
}

TEST(TarErrorTextTest, DescribesAnInvalidHeaderWithItsOffset)
{
    const ExtractError error = ReadError{ InvalidHeader{ .offset = 512 } };

    EXPECT_EQ(describeExtractError(error), "the archive has an invalid header at offset 512");
    EXPECT_FALSE(systemFailureOf(error));
}

TEST(TarErrorTextTest, DescribesAnUnsupportedEntry)
{
    const ExtractError error = ReadError{ UnsupportedEntry{ .path = "dev/null", .type = '3' } };

    EXPECT_EQ(describeExtractError(error), "the archive holds 'dev/null', a kind of entry that is not supported");
    EXPECT_FALSE(systemFailureOf(error));
}

TEST(TarErrorTextTest, DescribesADirectoryThatCannotBeOpenedWithWhatTheSystemSaid)
{
    const auto denied = std::make_error_code(std::errc::permission_denied);
    const ExtractError error = CannotOpenDirectory{ .path = "/out", .code = denied };

    EXPECT_EQ(describeExtractError(error), "cannot open '/out': " + denied.message());
    EXPECT_EQ(systemFailureOf(error), denied);
}

TEST(TarErrorTextTest, DescribesAnUnsafePath)
{
    const ExtractError error = UnsafeMemberPath{ .path = "../x" };

    EXPECT_EQ(describeExtractError(error), "the archive holds the unsafe path '../x'");
    EXPECT_FALSE(systemFailureOf(error));
}

TEST(TarErrorTextTest, DescribesAnUnsafeLink)
{
    const ExtractError error = UnsafeLinkTarget{ .path = "a", .target = "/etc" };

    EXPECT_EQ(describeExtractError(error), "the archive links 'a' to '/etc', which is not allowed");
    EXPECT_FALSE(systemFailureOf(error));
}

TEST(TarErrorTextTest, DescribesAMemberThatCannotBeWrittenWithWhatTheSystemSaid)
{
    const auto full = std::make_error_code(std::errc::no_space_on_device);
    const ExtractError error = CannotWriteMember{ .path = "a", .code = full };

    EXPECT_EQ(describeExtractError(error), "cannot write 'a': " + full.message());
    EXPECT_EQ(systemFailureOf(error), full);
}

TEST(TarErrorTextTest, BlamesTheArchiveForAMemberItsOwnContentsRefuse)
{
    for (const std::errc fault : { std::errc::file_exists, std::errc::no_such_file_or_directory, std::errc::not_a_directory, std::errc::is_a_directory, std::errc::filename_too_long }) {
        const auto code = std::make_error_code(fault);
        const ExtractError error = CannotWriteMember{ .path = "a", .code = code };

        EXPECT_EQ(describeExtractError(error), "cannot write 'a': " + code.message());
        EXPECT_FALSE(systemFailureOf(error)) << code.message();
    }
}
