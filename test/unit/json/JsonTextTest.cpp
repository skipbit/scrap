#include "json/JsonText.h"

#include "json/JsonParser.h"
#include "json/JsonValue.h"

#include <gtest/gtest.h>

#include <string>

namespace scrap::Json {

TEST(JsonTextTest, Quoted_EscapesWhatAStringCannotHold)
{
    EXPECT_EQ(quoted("a\"b\\c\n\x01/d"), R"("a\"b\\c\u000a\u0001/d")");
}

TEST(JsonTextTest, ToText_IndentsEachLevel)
{
    const Value value{ Object{
        { .name = "list", .value = { Array{ Value{ Number{ "1" } }, Value{ true }, Value{} } } },
        { .name = "object", .value = { Object{ { .name = "key", .value = { std::string{ "text" } } } } } },
    } };

    EXPECT_EQ(toText(value), R"({
  "list": [
    1,
    true,
    null
  ],
  "object": {
    "key": "text"
  }
})");
}

TEST(JsonTextTest, ToText_KeepsEmptyOnesOnOneLine)
{
    EXPECT_EQ(toText(Value{ Array{} }), "[]");
    EXPECT_EQ(toText(Value{ Object{} }), "{}");
}

TEST(JsonTextTest, ToText_IsReadBackAsTheSameValue)
{
    const Value value{ Object{ { .name = "a\"\t", .value = { Array{ Value{ std::string{ "\\\n" } }, Value{ false } } } } } };

    const auto read = parse(toText(value));

    ASSERT_TRUE(read.has_value());
    EXPECT_EQ(*read, value);
}

}  // namespace scrap::Json
