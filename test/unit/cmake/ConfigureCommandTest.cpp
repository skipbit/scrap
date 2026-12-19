#include "cmake/ConfigureCommand.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using scrap::Cmake::configureCommand;

/**
 * What the project is given comes last, so it wins over what scrap gives.
 */
TEST(ConfigureCommandTest, GivesTheArgumentsOfTheProjectLast)
{
    const auto command = configureCommand("/usr/bin/cmake",
                                          { .source = "/p/src", .binary = "/p/b", .toolchainFile = "/p/t.cmake", .prefix = "/p/i", .generator = { .name = "Ninja", .program = "/usr/bin/ninja" }, .buildType = "Debug", .arguments = { "-DBUILD_GMOCK=OFF", "-DX=a b" } });

    EXPECT_EQ(command,
              (std::vector<std::string>{ "/usr/bin/cmake", "-S", "/p/src", "-B", "/p/b", "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=/usr/bin/ninja", "-DCMAKE_TOOLCHAIN_FILE=/p/t.cmake", "-DCMAKE_BUILD_TYPE=Debug", "-DCMAKE_INSTALL_PREFIX=/p/i", "-DCMAKE_INSTALL_LIBDIR:PATH=lib", "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_GMOCK=OFF", "-DX=a b" }));
}
