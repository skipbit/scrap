#include "command/StartFailureText.h"

#include <gtest/gtest.h>

#include <string>
#include <system_error>

using scrap::Command::renderExecutableNotStarted;

/**
 * An executable that cannot be started is named with the system's reason,
 * and one it has no permission to start points at the permissions.
 */
TEST(StartFailureTextTest, RendersAnExecutableThatCannotBeStarted)
{
    const auto code = std::make_error_code(std::errc::permission_denied);

    EXPECT_EQ(renderExecutableNotStarted("/home/me/work/hello/build/debug/bin/hello", code),
              "error: cannot run '/home/me/work/hello/build/debug/bin/hello': " + code.message()
                  + "\n"
                    "hint: check the permissions of the path\n");
}

/**
 * An executable that cannot be started for its arguments points at them.
 */
TEST(StartFailureTextTest, RendersAnExecutableStartedWithTooLongArguments)
{
    const auto code = std::make_error_code(std::errc::argument_list_too_long);

    EXPECT_EQ(renderExecutableNotStarted("/home/me/work/hello/build/debug/bin/hello", code),
              "error: cannot run '/home/me/work/hello/build/debug/bin/hello': " + code.message()
                  + "\n"
                    "hint: pass fewer or shorter arguments\n");
}

/**
 * An executable that cannot be started for any other reason points at
 * whether it runs on this system at all.
 */
TEST(StartFailureTextTest, RendersAnExecutableThisSystemCannotRun)
{
    const auto code = std::make_error_code(std::errc::executable_format_error);

    EXPECT_EQ(renderExecutableNotStarted("/home/me/work/hello/build/debug/bin/hello", code),
              "error: cannot run '/home/me/work/hello/build/debug/bin/hello': " + code.message()
                  + "\n"
                    "hint: check that the executable can be run on this system\n");
}
