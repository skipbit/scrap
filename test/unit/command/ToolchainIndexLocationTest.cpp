#include "command/ToolchainIndexLocation.h"

#include "command/RuntimeEnvironment.h"

#include <gtest/gtest.h>

#include <optional>

using namespace scrap::Command;

TEST(ToolchainIndexLocationTest, TheOfficialIndexWasServedElsewhereBefore)
{
    const auto location = toolchainIndexLocation(RuntimeEnvironment{});

    EXPECT_EQ(location.url, "https://skipbit.github.io/scrap-toolchain/index.toml");
    EXPECT_EQ(location.formerUrl, "https://raw.githubusercontent.com/skipbit/scrap-toolchain/main/index.toml");
}

TEST(ToolchainIndexLocationTest, AnIndexTheEnvironmentNamesIsOnlyThere)
{
    RuntimeEnvironment env;
    env.toolchainIndexUrl = "https://example.com/index.toml";

    const auto location = toolchainIndexLocation(env);

    EXPECT_EQ(location.url, "https://example.com/index.toml");
    EXPECT_EQ(location.formerUrl, std::nullopt);
}
