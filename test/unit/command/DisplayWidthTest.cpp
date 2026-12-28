#include "command/DisplayWidth.h"

#include <gtest/gtest.h>

using namespace scrap::Command;

TEST(DisplayWidthTest, CountsOneColumnForALetter)
{
    EXPECT_EQ(displayWidth(""), 0U);
    EXPECT_EQ(displayWidth("gcc@15.2.0"), 10U);
    EXPECT_EQ(displayWidth("\xC3\xA9"), 1U);  // U+00E9, e with an acute accent
}

TEST(DisplayWidthTest, CountsTwoColumnsForAWideCharacter)
{
    EXPECT_EQ(displayWidth("\xE6\x97\xA5\xE6\x9C\xAC"), 4U);  // U+65E5 U+672C, two ideographs
    EXPECT_EQ(displayWidth("\xED\x95\x9C"), 2U);              // U+D55C, a Hangul syllable
    EXPECT_EQ(displayWidth("\xEF\xBC\xA1"), 2U);              // U+FF21, a fullwidth letter
    EXPECT_EQ(displayWidth("\xF0\x9F\x98\x80"), 2U);          // U+1F600, an emoji
}

/**
 * A name on macOS can hold a letter apart from its mark, or a syllable apart
 * from its consonants, which a terminal draws as one.
 */
TEST(DisplayWidthTest, CountsNoColumnForACharacterDrawnOverTheOneBefore)
{
    EXPECT_EQ(displayWidth("e\xCC\x81"), 1U);                             // U+0301, an acute accent
    EXPECT_EQ(displayWidth("\xE3\x82\xAB\xE3\x82\x99"), 2U);              // U+30AB U+3099, a kana and its voiced mark
    EXPECT_EQ(displayWidth("\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB"), 2U);  // U+1112 U+1161 U+11AB, a syllable in three parts
}

TEST(DisplayWidthTest, CountsOneColumnForAByteOutsideAnySequence)
{
    EXPECT_EQ(displayWidth("\xFF"), 1U);
    EXPECT_EQ(displayWidth("a\xE6\x97"), 3U);  // the first two of the three bytes of U+65E5
}

TEST(DisplayWidthTest, CountsTheEndsOfARangeAndNotWhatIsNextToIt)
{
    EXPECT_EQ(displayWidth("\xCB\xBF"), 1U);      // U+02FF
    EXPECT_EQ(displayWidth("\xCC\x80"), 0U);      // U+0300
    EXPECT_EQ(displayWidth("\xCD\xAF"), 0U);      // U+036F
    EXPECT_EQ(displayWidth("\xCD\xB0"), 1U);      // U+0370
    EXPECT_EQ(displayWidth("\xE1\x84\x80"), 2U);  // U+1100
    EXPECT_EQ(displayWidth("\xE1\x85\x9F"), 2U);  // U+115F
}
