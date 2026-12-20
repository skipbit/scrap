#include "command/DependencyEditText.h"

#include "project/DependencyGraph.h"
#include "project/Lockfile.h"
#include "project/ManifestError.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>

using namespace scrap::Command;
using namespace scrap::Project;

namespace {

/**
 * The entry of scrap.lock for @p name, at the commit of 40 times @p digit.
 */
LockedDependency lockedAt(const std::string& name, const char digit)
{
    return { .name = name, .source = LockedGit{ .source = { .repository = "https://example.org/a.git", .point = GitPointKind::Branch, .pointName = "main" }, .commit = std::string(40, digit) } };
}

}  // namespace

/**
 * An addition tells what scrap.lock has anew, the dependency itself among
 * them unless another dependency had brought it there already.
 */
TEST(DependencyEditTextTest, TellsWhatAnAdditionAdds)
{
    const Lockfile none;
    const Lockfile a{ .dependencies = { lockedAt("a", '1') } };
    const Lockfile both{ .dependencies = { lockedAt("a", '1'), lockedAt("b", '2') } };

    EXPECT_EQ(renderAddition("a", none, both), "Added 'a' at 111111111111\nAdded 'b' at 222222222222\n");
    EXPECT_EQ(renderAddition("a", a, a), "Added 'a'\n");
}

/**
 * What cannot be declared is told by the name typed and the key, without a
 * place in a file that holds no such line.
 */
TEST(DependencyEditTextTest, TellsWhatCannotBeDeclaredWithoutAPlace)
{
    const ManifestError error{ .file = "scrap.toml", .position = SourcePosition{ .line = 9, .column = 1 }, .key = "dependencies.a.rev", .message = "must be a commit" };

    EXPECT_EQ(renderUndeclarable("a\n", error), "error: cannot add the dependency 'a\\x0A': dependencies.a.rev must be a commit\nhint: correct the command line and run the command again\n");
}
