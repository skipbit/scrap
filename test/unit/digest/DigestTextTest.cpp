#include "digest/DigestText.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

using scrap::Digest::isCommitId;
using scrap::Digest::isSha256Digest;
using scrap::Digest::isSha256Hex;
using scrap::Digest::sha256Digest;
using scrap::Digest::sha256HexOf;

namespace {

const std::string Hex(64, 'a');

}  // anonymous namespace

TEST(DigestTextTest, AcceptsSixtyFourLowercaseHexDigits)
{
    EXPECT_TRUE(isSha256Hex(Hex));
    EXPECT_TRUE(isSha256Hex("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
}

TEST(DigestTextTest, RefusesHexThatIsUppercaseOrOfAnotherLength)
{
    EXPECT_FALSE(isSha256Hex(std::string(64, 'A')));
    EXPECT_FALSE(isSha256Hex(std::string(63, 'a')));
    EXPECT_FALSE(isSha256Hex(std::string(65, 'a')));
    EXPECT_FALSE(isSha256Hex(std::string(63, 'a') + "g"));
    EXPECT_FALSE(isSha256Hex(""));
}

TEST(DigestTextTest, AcceptsADigestWithItsPrefix)
{
    EXPECT_TRUE(isSha256Digest("sha256:" + Hex));
}

TEST(DigestTextTest, RefusesADigestWithoutItsPrefixOrWithAnotherOne)
{
    EXPECT_FALSE(isSha256Digest(Hex));
    EXPECT_FALSE(isSha256Digest("sha512:" + Hex));
    EXPECT_FALSE(isSha256Digest("SHA256:" + Hex));
}

TEST(DigestTextTest, RefusesADigestWhoseDigitsAreUppercaseOrOfAnotherLength)
{
    EXPECT_FALSE(isSha256Digest("sha256:" + std::string(64, 'A')));
    EXPECT_FALSE(isSha256Digest("sha256:" + std::string(63, 'a')));
    EXPECT_FALSE(isSha256Digest("sha256:" + std::string(65, 'a')));
}

TEST(DigestTextTest, ComposesADigestFromItsDigits)
{
    EXPECT_EQ(sha256Digest(Hex), "sha256:" + Hex);
    EXPECT_TRUE(isSha256Digest(sha256Digest(Hex)));
}

TEST(DigestTextTest, TakesTheDigitsOutOfADigest)
{
    EXPECT_EQ(sha256HexOf(sha256Digest(Hex)), Hex);
}

TEST(DigestTextTest, TakesNoDigitsOutOfTextThatIsNotADigest)
{
    EXPECT_EQ(sha256HexOf(Hex), std::nullopt);
    EXPECT_EQ(sha256HexOf("sha256:"), std::nullopt);
    EXPECT_EQ(sha256HexOf("sha256:" + std::string(63, 'a')), std::nullopt);
    EXPECT_EQ(sha256HexOf("sha256:" + std::string(64, 'A')), std::nullopt);
    EXPECT_EQ(sha256HexOf(""), std::nullopt);
}

/**
 * The id of a commit is 40 lowercase hexadecimal digits, or 64 where the
 * repository uses SHA-256.
 */
TEST(DigestTextTest, CommitIdsHaveFortyOrSixtyFourDigits)
{
    EXPECT_TRUE(isCommitId("0123456789abcdef0123456789abcdef01234567"));
    EXPECT_TRUE(isCommitId(std::string(64, 'a')));
    EXPECT_FALSE(isCommitId(std::string(39, 'a')));
    EXPECT_FALSE(isCommitId(std::string(41, 'a')));
    EXPECT_FALSE(isCommitId(std::string(40, 'A')));
    EXPECT_FALSE(isCommitId(std::string(39, 'a') + "g"));
    EXPECT_FALSE(isCommitId(""));
}
