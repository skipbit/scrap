#include "archive/Archive.h"

#include "support/StoredGz.h"
#include "support/StoredXz.h"
#include "support/TarArchiveBuilder.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

using scrap::Archive::unpack;
using scrap::TestSupport::storedGz;
using scrap::TestSupport::storedXz;
using scrap::TestSupport::TempDirectory;
using scrap::TestTar::endMarker;
using scrap::TestTar::fileEntry;

namespace {

constexpr std::uint64_t AmpleSizeLimit = 1024 * 1024;

std::string helloTar()
{
    return fileEntry("hello.txt", "hello\n") + endMarker();
}

}  // anonymous namespace

TEST(ArchiveTest, UnpacksAnXzFile)
{
    const TempDirectory temp;
    const auto file = temp.writeFile("source.tar.xz", storedXz(helloTar()));
    const auto into = temp.makeDirectory("into");

    ASSERT_TRUE(unpack(file, into, AmpleSizeLimit).has_value());

    EXPECT_EQ(temp.readFile(into / "hello.txt"), "hello\n");
}

TEST(ArchiveTest, UnpacksAGzipFile)
{
    const TempDirectory temp;
    const auto file = temp.writeFile("source.tar.gz", storedGz(helloTar()));
    const auto into = temp.makeDirectory("into");

    ASSERT_TRUE(unpack(file, into, AmpleSizeLimit).has_value());

    EXPECT_EQ(temp.readFile(into / "hello.txt"), "hello\n");
}

TEST(ArchiveTest, TellsTheCompressionByTheContentAlone)
{
    const TempDirectory temp;
    const auto gzipNamedXz = temp.writeFile("source.tar.xz", storedGz(helloTar()));
    const auto xzNamedOtherwise = temp.writeFile("download", storedXz(helloTar()));
    const auto first = temp.makeDirectory("first");
    const auto second = temp.makeDirectory("second");

    ASSERT_TRUE(unpack(gzipNamedXz, first, AmpleSizeLimit).has_value());
    ASSERT_TRUE(unpack(xzNamedOtherwise, second, AmpleSizeLimit).has_value());

    EXPECT_EQ(temp.readFile(first / "hello.txt"), "hello\n");
    EXPECT_EQ(temp.readFile(second / "hello.txt"), "hello\n");
}

TEST(ArchiveTest, RefusesAFileThatIsNeitherXzNorGzip)
{
    const TempDirectory temp;
    const auto file = temp.writeFile("source.tar", helloTar());
    const auto into = temp.makeDirectory("into");

    const auto unpacked = unpack(file, into, AmpleSizeLimit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().reason, "the archive is neither an xz nor a gzip file");
    EXPECT_FALSE(unpacked.error().code);
    EXPECT_TRUE(std::filesystem::is_empty(into));
}

TEST(ArchiveTest, RefusesAnEmptyFile)
{
    const TempDirectory temp;
    const auto file = temp.writeFile("source.tar.gz", "");
    const auto into = temp.makeDirectory("into");

    const auto unpacked = unpack(file, into, AmpleSizeLimit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().reason, "the archive is neither an xz nor a gzip file");
}

TEST(ArchiveTest, ReportsAFileThatCannotBeRead)
{
    const TempDirectory temp;
    const auto into = temp.makeDirectory("into");

    const auto unpacked = unpack(temp.path() / "missing.tar.gz", into, AmpleSizeLimit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().code, std::make_error_code(std::errc::no_such_file_or_directory));
    EXPECT_EQ(unpacked.error().reason, "cannot read the archive: " + unpacked.error().code.message());
}

TEST(ArchiveTest, ReportsACorruptGzipFile)
{
    const TempDirectory temp;
    std::string content = storedGz(helloTar());
    ++content[content.size() - 8];  // the first byte of the CRC
    const auto file = temp.writeFile("source.tar.gz", content);
    const auto into = temp.makeDirectory("into");

    const auto unpacked = unpack(file, into, AmpleSizeLimit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().reason, "the archive is corrupt");
    EXPECT_FALSE(unpacked.error().code);
}

TEST(ArchiveTest, ReportsAGzipFileThatEndsTooSoon)
{
    const TempDirectory temp;
    std::string content = storedGz(helloTar());
    content.resize(content.size() - 4);
    const auto file = temp.writeFile("source.tar.gz", content);
    const auto into = temp.makeDirectory("into");

    const auto unpacked = unpack(file, into, AmpleSizeLimit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().reason, "the archive ends too soon");
}

TEST(ArchiveTest, ReportsWhatTheTarArchiveHolds)
{
    const TempDirectory temp;
    const auto file = temp.writeFile("source.tar.xz", storedXz(fileEntry("../escape.txt", "out\n") + endMarker()));
    const auto into = temp.makeDirectory("into");

    const auto unpacked = unpack(file, into, AmpleSizeLimit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().reason, "the archive holds the unsafe path '../escape.txt'");
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "escape.txt"));
}

TEST(ArchiveTest, ReportsADirectoryThatCannotBeOpened)
{
    const TempDirectory temp;
    const auto file = temp.writeFile("source.tar.gz", storedGz(helloTar()));

    const auto unpacked = unpack(file, temp.path() / "missing", AmpleSizeLimit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().code, std::make_error_code(std::errc::no_such_file_or_directory));
}

TEST(ArchiveTest, UnpacksATarArchiveOfExactlyTheSizeLimit)
{
    const TempDirectory temp;
    const auto file = temp.writeFile("source.tar.xz", storedXz(helloTar()));
    const auto into = temp.makeDirectory("into");

    ASSERT_TRUE(unpack(file, into, helloTar().size()).has_value());

    EXPECT_EQ(temp.readFile(into / "hello.txt"), "hello\n");
}

TEST(ArchiveTest, ReportsATarArchivePastTheSizeLimit)
{
    const TempDirectory temp;
    const auto file = temp.writeFile("source.tar.gz", storedGz(helloTar()));
    const auto into = temp.makeDirectory("into");
    const std::uint64_t limit = helloTar().size() - 1;

    const auto unpacked = unpack(file, into, limit);

    ASSERT_FALSE(unpacked.has_value());
    EXPECT_EQ(unpacked.error().reason, "the archive holds more than " + std::to_string(limit) + " bytes once unpacked");
    EXPECT_FALSE(unpacked.error().code);
    EXPECT_EQ(unpacked.error().sizeLimit, limit);
}
