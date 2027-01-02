#include "mold/MoldParser.h"

#include "mold/Mold.h"
#include "project/ManifestError.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Mold {

namespace {

/// What every library must state, for a test to add to.
constexpr std::string_view Required = R"(name = "fmt"
version = "11.1.4"
license = "MIT"
url = "https://example.com/fmt-11.1.4.tar.gz"
sha256 = "0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789abcdef"
headers = ["fmt/format.h"]
)";

/**
 * Required with @p more after it.
 */
ParsedMold parseWith(const std::string_view more)
{
    return parseMold(std::string{ Required } + std::string{ more }, "mold.toml");
}

/**
 * The keys the errors of @p parsed are about, in order.
 */
std::vector<std::string> keysOf(const ParsedMold& parsed)
{
    std::vector<std::string> keys;
    for (const Project::ManifestError& error : parsed.errors) {
        keys.push_back(error.key);
    }
    return keys;
}

}  // namespace

TEST(MoldParserTest, Parse_ReadsWhatALibraryMustState)
{
    const ParsedMold parsed = parseWith("");

    EXPECT_TRUE(parsed.errors.empty());
    EXPECT_EQ(parsed.mold.name, "fmt");
    EXPECT_EQ(parsed.mold.version, "11.1.4");
    EXPECT_EQ(parsed.mold.revision, 0U);
    EXPECT_EQ(parsed.mold.kind, MoldKind::Library);
    EXPECT_EQ(parsed.mold.license, "MIT");
    EXPECT_EQ(parsed.mold.url, "https://example.com/fmt-11.1.4.tar.gz");
    EXPECT_EQ(parsed.mold.sha256, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    EXPECT_FALSE(parsed.mold.compatibility.has_value());
    EXPECT_EQ(parsed.mold.headers, (std::vector<std::filesystem::path>{ "fmt/format.h" }));
}

TEST(MoldParserTest, Parse_ReadsEveryOtherKey)
{
    const ParsedMold parsed = parseWith(R"(revision = 2
kind = "library"
description = "A formatting library"
homepage = "https://fmt.dev"
compat = "11.1"
build = "cmake"
libs = ["fmt"]
cmake-args = ["-DFMT_TEST=OFF"]

[platforms]
supported = ["linux-x86_64", "darwin-aarch64"]
unsupported = ["linux-aarch64"]

[dependencies]
a = "1.2"
b = { version = "0.3", public = true }
)");

    EXPECT_TRUE(parsed.errors.empty());
    const Mold& mold = parsed.mold;
    EXPECT_EQ(mold.revision, 2U);
    EXPECT_EQ(mold.description, "A formatting library");
    EXPECT_EQ(mold.homepage, "https://fmt.dev");
    EXPECT_EQ(mold.compatibility, "11.1");
    EXPECT_TRUE(mold.build.withCmake);
    EXPECT_EQ(mold.build.cmakeLibraries, (std::vector<std::string>{ "fmt" }));
    EXPECT_EQ(mold.build.cmakeArguments, (std::vector<std::string>{ "-DFMT_TEST=OFF" }));
    EXPECT_EQ(mold.platforms.supported, (std::vector<std::string>{ "linux-x86_64", "darwin-aarch64" }));
    EXPECT_EQ(mold.platforms.unsupported, (std::vector<std::string>{ "linux-aarch64" }));
    ASSERT_EQ(mold.dependencies.size(), 2U);
    EXPECT_EQ(mold.dependencies[0].name, "a");
    EXPECT_EQ(mold.dependencies[0].version, "1.2");
    EXPECT_FALSE(mold.dependencies[0].forwardsPublicSettings);
    EXPECT_EQ(mold.dependencies[1].version, "0.3");
    EXPECT_TRUE(mold.dependencies[1].forwardsPublicSettings);
}

TEST(MoldParserTest, Parse_ReportsEveryMissingKey)
{
    EXPECT_EQ(keysOf(parseMold("", "mold.toml")), (std::vector<std::string>{ "name", "version", "license", "url", "sha256", "headers" }));
}

TEST(MoldParserTest, Parse_AsksNoHeadersOfATool)
{
    const ParsedMold parsed = parseMold(R"(name = "cmake"
version = "4.0"
kind = "tool"
license = "BSD-3-Clause"
url = "https://example.com/cmake.tar.gz"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
)",
                                        "mold.toml");

    EXPECT_TRUE(parsed.errors.empty());
    EXPECT_EQ(parsed.mold.kind, MoldKind::Tool);
}

TEST(MoldParserTest, Parse_ReportsAnEmptyListOfHeaders)
{
    std::string text{ Required };
    const std::string headers = R"(["fmt/format.h"])";
    text.replace(text.find(headers), headers.size(), "[]");

    EXPECT_EQ(keysOf(parseMold(text, "mold.toml")), (std::vector<std::string>{ "headers" }));
}

TEST(MoldParserTest, Parse_AsksNoHeadersOfAKindItCannotRead)
{
    std::string text{ Required };
    const std::string headers = "headers = [\"fmt/format.h\"]\n";
    text.replace(text.find(headers), headers.size(), "kind = 1\n");

    EXPECT_EQ(keysOf(parseMold(text, "mold.toml")), (std::vector<std::string>{ "kind" }));
}

TEST(MoldParserTest, Parse_ReportsANameThatStartsWithADot)
{
    std::string text{ Required };
    text.replace(text.find("\"fmt\""), 5, "\".fmt\"");

    const ParsedMold parsed = parseMold(text, "mold.toml");

    EXPECT_EQ(keysOf(parsed), (std::vector<std::string>{ "name" }));
    ASSERT_FALSE(parsed.errors.empty());
    EXPECT_EQ(parsed.errors.front().message, "must not start with a dot");
}

TEST(MoldParserTest, Parse_ReportsAValueItCannotTake)
{
    const std::vector<std::pair<std::string, std::string>> cases{
        { "nosuch = 1", "nosuch" },
        { "revision = -1", "revision" },
        { "revision = 1.0", "revision" },
        { "revision = \"1\"", "revision" },
        { "kind = \"program\"", "kind" },
        { "description = 1", "description" },
        { "compat = \"11.x\"", "compat" },
        { "build = \"make\"", "build" },
        { "[lib]\nsrc = [\"../a.cc\"]", "lib.src" },
        { "platforms = []", "platforms" },
        { "[platforms]\nother = []", "platforms.other" },
        { "[platforms]\nsupported = [\"windows-x86_64\"]", "platforms.supported" },
        { "[platforms]\nsupported = [\"linux-x86_64\"]\nunsupported = [\"linux-x86_64\"]", "platforms.unsupported" },
        { "dependencies = []", "dependencies" },
        { "[dependencies]\na = 1", "dependencies.a" },
        { "[dependencies]\na = \"1.x\"", "dependencies.a" },
        { "[dependencies]\na = {}", "dependencies.a.version" },
        { "[dependencies]\na = { version = \"1\", channel = \"b\" }", "dependencies.a.channel" },
        { "[dependencies]\na = { version = \"1\", public = 1 }", "dependencies.a.public" },
        { "[dependencies]\n\"../a\" = \"1\"", "dependencies.../a" },
        { "[dependencies]\n\"\" = \"1\"", "dependencies" },
        { "[dependencies]\n\".a\" = \"1\"", "dependencies..a" },
    };
    for (const auto& [text, key] : cases) {
        EXPECT_EQ(keysOf(parseWith(text + "\n")), (std::vector<std::string>{ key })) << text;
    }
}

TEST(MoldParserTest, Parse_ReportsEveryErrorInHowItIsBuilt)
{
    const ParsedMold parsed = parseWith(R"(build = "make"
libs = ["a/b", "z"]

[lib]
src = ["../out.cc", 1, 2, "in.cc"]
link-flags = ["-lz"]
nosuch = 1
public = { include-dirs = ["/usr/include"], other = 1 }
)");

    EXPECT_EQ(keysOf(parsed), (std::vector<std::string>{ "build", "libs", "lib.link-flags", "lib.nosuch", "lib.src", "lib.src", "lib.src", "lib.public.other", "lib.public.include-dirs", "libs" }));
}

TEST(MoldParserTest, Parse_TakesOnlyNumbersJoinedByDotsAsTheVersion)
{
    for (const std::string version : { "11.1.4+1", "v11", "1.0-rc1", "11." }) {
        std::string text{ Required };
        text.replace(text.find("11.1.4"), 6, version);

        EXPECT_EQ(keysOf(parseMold(text, "mold.toml")), (std::vector<std::string>{ "version" })) << version;
    }
}

TEST(MoldParserTest, Parse_TellsWhereATomlErrorIs)
{
    const ParsedMold parsed = parseMold("name = \"fmt\"\nversion = \n", "mold.toml");

    ASSERT_EQ(parsed.errors.size(), 1U);
    ASSERT_TRUE(parsed.errors.front().position.has_value());
    EXPECT_EQ(parsed.errors.front().position->line, 2U);
}

TEST(MoldTest, VersionDirectoryName_AddsTheRevisionFromTheFirst)
{
    Mold mold;
    mold.version = "11.1.4";
    EXPECT_EQ(versionDirectoryName(mold), "11.1.4");

    mold.revision = 1;
    EXPECT_EQ(versionDirectoryName(mold), "11.1.4+1");
}

}  // namespace scrap::Mold
