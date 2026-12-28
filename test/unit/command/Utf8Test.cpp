#include "command/Utf8.h"

#include <gtest/gtest.h>

#include <string_view>

using namespace scrap::Command;

namespace {

void expectCharacter(const std::string_view text, const char32_t codePoint)
{
    const auto character = utf8CharacterAt(text, 0);
    ASSERT_TRUE(character.has_value());
    EXPECT_EQ(character->codePoint, codePoint);
    EXPECT_EQ(character->length, text.size());
}

}  // anonymous namespace

TEST(Utf8Test, ReadsTheFirstAndLastCharacterOfEachLength)
{
    expectCharacter(std::string_view{ "\0", 1 }, 0x0U);
    expectCharacter("\x7F", 0x7FU);
    expectCharacter("\xC2\x80", 0x80U);
    expectCharacter("\xDF\xBF", 0x7FFU);
    expectCharacter("\xE0\xA0\x80", 0x800U);
    expectCharacter("\xEF\xBF\xBF", 0xFFFFU);
    expectCharacter("\xF0\x90\x80\x80", 0x10000U);
    expectCharacter("\xF4\x8F\xBF\xBF", 0x10FFFFU);
}

TEST(Utf8Test, ReadsTheCharacterAtTheIndex)
{
    const auto character = utf8CharacterAt("a\xE6\x97\xA5z", 1);

    ASSERT_TRUE(character.has_value());
    EXPECT_EQ(character->codePoint, 0x65E5U);
    EXPECT_EQ(character->length, 3U);
}

TEST(Utf8Test, ReadsNothingFromBytesThatAreNotWellFormed)
{
    EXPECT_FALSE(utf8CharacterAt("\x80", 0).has_value());              // a trailing byte alone
    EXPECT_FALSE(utf8CharacterAt("\xE6\x97", 0).has_value());          // cut short
    EXPECT_FALSE(utf8CharacterAt("\xE6\x97z", 0).has_value());         // another character inside
    EXPECT_FALSE(utf8CharacterAt("\xC0\xAF", 0).has_value());          // longer than it needs to be
    EXPECT_FALSE(utf8CharacterAt("\xED\xA0\x80", 0).has_value());      // a surrogate
    EXPECT_FALSE(utf8CharacterAt("\xF4\x90\x80\x80", 0).has_value());  // above U+10FFFF
}
