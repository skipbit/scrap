#include "command/DependencySourceOptions.h"

#include "command/ParsedOptions.h"
#include "project/Manifest.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <map>
#include <string>
#include <variant>

using namespace scrap::Command;
using namespace scrap::Project;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * The options of a command given @p values, each a string.
 */
ParsedOptions optionsOf(const std::map<std::string, std::string>& values)
{
    ParsedOptions options;
    for (const auto& [name, value] : values) {
        options.named.emplace(name, value);
    }
    return options;
}

/**
 * The first line of what is reported for @p values, or "<source>" when they
 * name one.
 */
std::string faultOf(const std::map<std::string, std::string>& values)
{
    const auto source = requestedSource(optionsOf(values));
    return source.has_value() ? "<source>" : source.error().substr(0, source.error().find('\n'));
}

/**
 * The path written for @p path, typed in @p workingDirectory, in a project at
 * /work/app.
 */
std::string writtenPath(const std::string& path, const std::filesystem::path& workingDirectory)
{
    const DependencySource source = sourceFrom(PathSource{ .path = path }, workingDirectory, "/work/app");
    return std::get<PathSource>(source).path.generic_string();
}

}  // namespace

/**
 * Each option names its source, with the value as typed.
 */
TEST(DependencySourceOptionsTest, ReadsEachSource)
{
    const auto git = requestedSource(optionsOf({ { "git", "g" } }));
    const auto tag = requestedSource(optionsOf({ { "git", "g" }, { "tag", "t" } }));
    const auto branch = requestedSource(optionsOf({ { "git", "g" }, { "branch", "b" } }));
    const auto rev = requestedSource(optionsOf({ { "git", "g" }, { "rev", "r" } }));
    const auto url = requestedSource(optionsOf({ { "url", "u" } }));
    const auto path = requestedSource(optionsOf({ { "path", "p" } }));

    EXPECT_EQ(std::get<GitSource>(git.value()), (GitSource{ .repository = "g", .point = GitPointKind::DefaultBranch, .pointName = {} }));
    EXPECT_EQ(std::get<GitSource>(tag.value()), (GitSource{ .repository = "g", .point = GitPointKind::Tag, .pointName = "t" }));
    EXPECT_EQ(std::get<GitSource>(branch.value()), (GitSource{ .repository = "g", .point = GitPointKind::Branch, .pointName = "b" }));
    EXPECT_EQ(std::get<GitSource>(rev.value()), (GitSource{ .repository = "g", .point = GitPointKind::Commit, .pointName = "r" }));
    EXPECT_EQ(std::get<UrlSource>(url.value()).url, "u");
    EXPECT_FALSE(std::get<UrlSource>(url.value()).sha256.has_value());
    EXPECT_EQ(std::get<PathSource>(path.value()).path, "p");
}

/**
 * No source, more than one, and a point of something other than a git
 * repository are reported by the options.
 */
TEST(DependencySourceOptionsTest, ReportsOptionsThatNameNoOneSource)
{
    EXPECT_EQ(faultOf({}), "error: nothing says where the dependency comes from");
    EXPECT_EQ(faultOf({ { "tag", "t" } }), "error: nothing says where the dependency comes from");
    EXPECT_EQ(faultOf({ { "git", "g" }, { "path", "p" } }), "error: --path cannot be given with --git");
    EXPECT_EQ(faultOf({ { "git", "g" }, { "tag", "t" }, { "rev", "r" } }), "error: --rev cannot be given with --tag");
    EXPECT_EQ(faultOf({ { "url", "u" }, { "branch", "b" } }), "error: --branch cannot be given with --url");
}

/**
 * A relative path is taken from where it was typed and written from the
 * project root; an absolute one, and an empty one to be reported, stay.
 */
TEST(DependencySourceOptionsTest, WritesAPathFromTheProjectRoot)
{
    EXPECT_EQ(writtenPath("../lib", "/work/app"), "../lib");
    EXPECT_EQ(writtenPath("../../lib/", "/work/app/src"), "../lib");
    EXPECT_EQ(writtenPath("vendor/./lib", "/work/app/src"), "src/vendor/lib");
    EXPECT_EQ(writtenPath("/opt/lib", "/work/app/src"), "/opt/lib");
    EXPECT_EQ(writtenPath("", "/work/app/src"), "");
}

/**
 * A path through a symbolic link is written as typed, unless a ".." after the
 * link would be read as undoing it.
 */
TEST(DependencySourceOptionsTest, FollowsALinkThatAParentComesAfter)
{
    const TempDirectory temp;
    const std::filesystem::path root = std::filesystem::canonical(temp.path());
    std::filesystem::create_directories(root / "app");
    std::filesystem::create_directories(root / "opt/pkgs/a");
    std::filesystem::create_directory_symlink(root / "opt/pkgs", root / "app/vendor");
    const auto written = [&root](const std::string& path) {
        const DependencySource source = sourceFrom(PathSource{ .path = path }, root / "app", root / "app");
        return std::get<PathSource>(source).path.generic_string();
    };

    EXPECT_EQ(written("vendor/a"), "vendor/a");
    EXPECT_EQ(written("vendor/a/../a/"), "vendor/a");
    EXPECT_EQ(written("vendor/../lib"), "../opt/lib");
    EXPECT_EQ(written((root / "app/vendor/a").string()), (root / "app/vendor/a").generic_string());
    EXPECT_EQ(written((root / "app/vendor/../lib").string()), (root / "opt/lib").generic_string());
}
