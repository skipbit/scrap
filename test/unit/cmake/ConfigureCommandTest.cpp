#include "cmake/ConfigureCommand.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

using scrap::Cmake::canIgnoreWarningErrors;
using scrap::Cmake::Configuration;
using scrap::Cmake::configureCommand;

/**
 * What the project is given comes last, so it wins over what scrap gives.
 */
TEST(ConfigureCommandTest, GivesTheArgumentsOfTheProjectLast)
{
    const auto command = configureCommand("/usr/bin/cmake",
                                          { .source = "/p/src", .binary = "/p/b", .toolchainFile = "/p/t.cmake", .prefix = "/p/i", .generator = { .name = "Ninja", .program = "/usr/bin/ninja" }, .buildType = "Debug", .ignoresWarningErrors = false, .arguments = { "-DBUILD_GMOCK=OFF", "-DX=a b" } });

    EXPECT_EQ(command,
              (std::vector<std::string>{ "/usr/bin/cmake", "-S", "/p/src", "-B", "/p/b", "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=/usr/bin/ninja", "-DCMAKE_TOOLCHAIN_FILE=/p/t.cmake", "-DCMAKE_BUILD_TYPE=Debug", "-DCMAKE_INSTALL_PREFIX=/p/i", "-DCMAKE_INSTALL_LIBDIR:PATH=lib", "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_GMOCK=OFF", "-DX=a b" }));
}

TEST(ConfigureCommandTest, IgnoresWhatMakesErrorsOfWarningsWhenAsked)
{
    Configuration configuration;
    configuration.arguments = { "-DX=1" };
    EXPECT_EQ(std::ranges::count(configureCommand("/usr/bin/cmake", configuration), "--compile-no-warning-as-error"), 0);

    configuration.ignoresWarningErrors = true;
    const auto command = configureCommand("/usr/bin/cmake", configuration);

    ASSERT_GE(command.size(), 2);
    EXPECT_EQ(command[command.size() - 2], "--compile-no-warning-as-error");
    EXPECT_EQ(command.back(), "-DX=1");
}

TEST(ConfigureCommandTest, TellsWhichVersionsCanIgnoreWarningErrors)
{
    EXPECT_TRUE(canIgnoreWarningErrors("3.24.0"));
    EXPECT_TRUE(canIgnoreWarningErrors("3.31.6-dirty"));
    EXPECT_TRUE(canIgnoreWarningErrors("4.0"));
    EXPECT_FALSE(canIgnoreWarningErrors("3.23.5"));
    EXPECT_FALSE(canIgnoreWarningErrors("2.40.0"));
    EXPECT_FALSE(canIgnoreWarningErrors("4"));
    EXPECT_FALSE(canIgnoreWarningErrors("unknown"));
    EXPECT_FALSE(canIgnoreWarningErrors(""));
}
