#include "command/Diagnostic.h"

#include <gtest/gtest.h>

using namespace scrap::Command;

/**
 * The notes follow the error and the hints come last, each on a line of its
 * own introduced by what it is.
 */
TEST(DiagnosticTest, RendersEachTextOnALineOfItsOwn)
{
    const Diagnostic diagnostic{ .message = "it failed", .notes = { "one", "two" }, .hints = { "try this", "or that" } };

    EXPECT_EQ(renderAsError(diagnostic), "error: it failed\nnote: one\nnote: two\nhint: try this\nhint: or that\n");
    EXPECT_EQ(renderAsError(Diagnostic{ .message = "it failed", .notes = {}, .hints = {} }), "error: it failed\n");
}

/**
 * A warning differs from the error in its first word alone, even when the
 * text holds the word error.
 */
TEST(DiagnosticTest, RendersAWarning)
{
    EXPECT_EQ(renderAsWarning(Diagnostic{ .message = "it says error: no", .notes = {}, .hints = { "try this" } }), "warning: it says error: no\nhint: try this\n");
}
