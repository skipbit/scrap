#include "process/CurrentExecutable.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>

using scrap::Process::currentExecutable;

TEST(CurrentExecutableTest, IsTheFileOfThisProgram)
{
    const std::optional<std::filesystem::path> executable = currentExecutable();

    ASSERT_TRUE(executable.has_value());
    EXPECT_EQ(*executable, std::filesystem::canonical(SCRAP_TEST_PROCESS_DIRECTORY) / "scrap_gtest_process");
}
