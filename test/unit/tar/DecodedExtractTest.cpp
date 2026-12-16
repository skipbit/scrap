#include "tar/DecodedExtract.h"

#include "support/TarArchiveBuilder.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using namespace scrap::Tar;
using namespace scrap::TestTar;
using scrap::TestSupport::TempDirectory;

namespace {

struct ConsumerStopped { };

/// Hands the pieces to the consumer in order and stops where it refuses one.
std::expected<void, DecodedExtractError<ConsumerStopped>> extractInPieces(const std::filesystem::path& directory, const std::uint64_t sizeLimit, const std::vector<std::string>& pieces)
{
    return extractDecoded<ConsumerStopped>(directory, sizeLimit, [&pieces](const auto& consume) -> std::expected<void, ConsumerStopped> {
        for (const auto& piece : pieces) {
            if (! consume(std::string_view{ piece })) {
                return std::unexpected(ConsumerStopped{});
            }
        }
        return {};
    });
}

}  // anonymous namespace

TEST(DecodedExtractTest, ExtractsPiecesThatTogetherReachTheLimit)
{
    const TempDirectory temp;
    const auto into = temp.makeDirectory("into");
    const std::vector<std::string> pieces{ fileEntry("hello.txt", "hello\n"), endMarker().substr(0, 512), endMarker().substr(512) };
    const std::uint64_t limit = pieces[0].size() + pieces[1].size() + pieces[2].size();

    const auto extracted = extractInPieces(into, limit, pieces);

    ASSERT_TRUE(extracted.has_value());
    EXPECT_EQ(temp.readFile(into / "hello.txt"), "hello\n");
}

TEST(DecodedExtractTest, RefusesPiecesThatTogetherGoPastTheLimit)
{
    const TempDirectory temp;
    const auto into = temp.makeDirectory("into");
    const std::vector<std::string> pieces{ fileEntry("hello.txt", "hello\n"), endMarker() };
    const std::uint64_t limit = pieces[0].size() + pieces[1].size() - 1;

    const auto extracted = extractInPieces(into, limit, pieces);

    ASSERT_FALSE(extracted.has_value());
    const auto* tooLarge = std::get_if<DecodedTooLarge>(&extracted.error());
    ASSERT_NE(tooLarge, nullptr);
    EXPECT_EQ(tooLarge->limit, limit);
}

TEST(DecodedExtractTest, DoesNotExtractThePieceThatGoesPastTheLimit)
{
    const TempDirectory temp;
    const auto into = temp.makeDirectory("into");
    const std::vector<std::string> pieces{ fileEntry("fits.txt", "fits\n"), fileEntry("crosses.txt", "crosses\n"), endMarker() };
    const std::uint64_t limit = pieces[0].size() + pieces[1].size() - 1;

    const auto extracted = extractInPieces(into, limit, pieces);

    ASSERT_FALSE(extracted.has_value());
    EXPECT_EQ(temp.readFile(into / "fits.txt"), "fits\n");
    EXPECT_FALSE(std::filesystem::exists(into / "crosses.txt"));
}
