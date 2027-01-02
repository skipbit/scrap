#include "project/Manifest.h"
#include "project/ManifestError.h"
#include "project/ManifestParser.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using namespace scrap::Project;

namespace {

constexpr std::string_view ManifestName = "scrap.toml";

/// The [package] table every manifest of these tests starts with.
const std::string PackageTable = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n";

/**
 * The dependencies @p dependencies, written after PackageTable, declares.
 */
std::vector<Dependency> dependenciesOf(const std::string& dependencies)
{
    const auto manifest = parseManifest(PackageTable + dependencies, ManifestName);
    EXPECT_TRUE(manifest.has_value()) << describe(manifest.error());
    return manifest.has_value() ? manifest->dependencies : std::vector<Dependency>{};
}

/**
 * The error @p dependencies, written after PackageTable, is reported with, or
 * "<read>" when it is read.
 */
std::string faultOf(const std::string& dependencies)
{
    const auto manifest = parseManifest(PackageTable + dependencies, ManifestName);
    return manifest.has_value() ? std::string{ "<read>" } : describe(manifest.error());
}

}  // namespace

/**
 * Each source is read with what names its point, and the entries come in
 * the order of their names. A commit id and a SHA-256 are kept in lower case.
 */
TEST(DependencyParserTest, ReadsWhereEachDependencyComesFrom)
{
    const auto dependencies = dependenciesOf(R"([dependencies]
tagged = { git = "https://example.org/tagged.git", tag = "v1.0" }
branched = { git = "https://example.org/branched.git", branch = "main" }
pinned = { git = "https://example.org/pinned.git", rev = "0123456789ABCDEF0123456789abcdef01234567" }
head = { git = "https://example.org/head.git" }
archive = { url = "https://example.org/a.tar.gz", sha256 = "ABCDEF0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789" }
unhashed = { url = "https://example.org/b.tar.xz" }
local = { path = "../local" }
)");

    ASSERT_EQ(dependencies.size(), 7);
    std::vector<std::string> names;
    names.reserve(dependencies.size());
    for (const Dependency& dependency : dependencies) {
        names.push_back(dependency.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{ "archive", "branched", "head", "local", "pinned", "tagged", "unhashed" }));

    const auto gitOf = [&](const std::size_t index) {
        return std::get<GitSource>(dependencies[index].source);
    };
    EXPECT_EQ(gitOf(5).repository, "https://example.org/tagged.git");
    EXPECT_EQ(gitOf(5).point, GitPointKind::Tag);
    EXPECT_EQ(gitOf(5).pointName, "v1.0");
    EXPECT_EQ(gitOf(1).point, GitPointKind::Branch);
    EXPECT_EQ(gitOf(1).pointName, "main");
    EXPECT_EQ(gitOf(4).point, GitPointKind::Commit);
    EXPECT_EQ(gitOf(4).pointName, "0123456789abcdef0123456789abcdef01234567");
    EXPECT_EQ(gitOf(2).point, GitPointKind::DefaultBranch);
    EXPECT_EQ(gitOf(2).pointName, "");

    const auto archive = std::get<UrlSource>(dependencies[0].source);
    EXPECT_EQ(archive.url, "https://example.org/a.tar.gz");
    EXPECT_EQ(archive.sha256, std::optional<std::string>{ "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789" });
    EXPECT_FALSE(std::get<UrlSource>(dependencies[6].source).sha256.has_value());

    EXPECT_EQ(std::get<PathSource>(dependencies[3].source).path, std::filesystem::path{ "../local" });
}

/**
 * What an entry says of how the dependency is built is read: public, build,
 * libs, cmake-args, and the library its lib table defines.
 */
TEST(DependencyParserTest, ReadsHowADependencyIsBuilt)
{
    const auto dependencies = dependenciesOf(R"([dependencies.gtest]
git = "https://example.org/googletest.git"
public = true

[dependencies.gtest.lib]
src = ["googletest/src/gtest-all.cc"]
include-dirs = ["googletest"]
defines = ["GTEST_HAS_PTHREAD=1"]

[dependencies.gtest.lib.public]
include-dirs = ["googletest/include"]

[dependencies.zlib]
path = "/opt/zlib"
build = "cmake"
libs = ["z"]
cmake-args = ["-DZLIB_BUILD_EXAMPLES=OFF"]
)");

    ASSERT_EQ(dependencies.size(), 2);
    const Dependency& gtest = dependencies[0];
    EXPECT_TRUE(gtest.forwardsPublicSettings);
    EXPECT_FALSE(gtest.build.withCmake);
    ASSERT_TRUE(gtest.build.definition.has_value());
    EXPECT_EQ(gtest.build.definition->sources, (std::vector<std::filesystem::path>{ "googletest/src/gtest-all.cc" }));
    EXPECT_EQ(gtest.build.definition->settings.includeDirectories, (std::vector<std::filesystem::path>{ "googletest" }));
    EXPECT_EQ(gtest.build.definition->settings.defines, (std::vector<std::string>{ "GTEST_HAS_PTHREAD=1" }));
    EXPECT_EQ(gtest.build.definition->publicSettings.includeDirectories, (std::vector<std::filesystem::path>{ "googletest/include" }));

    const Dependency& zlib = dependencies[1];
    EXPECT_FALSE(zlib.forwardsPublicSettings);
    EXPECT_TRUE(zlib.build.withCmake);
    EXPECT_EQ(zlib.build.cmakeLibraries, (std::vector<std::string>{ "z" }));
    EXPECT_EQ(zlib.build.cmakeArguments, (std::vector<std::string>{ "-DZLIB_BUILD_EXAMPLES=OFF" }));
    EXPECT_FALSE(zlib.build.definition.has_value());
}

/**
 * A manifest without [dependencies] declares none.
 */
TEST(DependencyParserTest, ReadsNoDependencyWhereNoneIsDeclared)
{
    EXPECT_TRUE(dependenciesOf("").empty());
    EXPECT_TRUE(dependenciesOf("[dependencies]\n").empty());
}

/**
 * A bare string is kept for the official registry and is reported with how
 * to write the dependency instead.
 */
TEST(DependencyParserTest, ReportsADependencyWrittenAsAString)
{
    EXPECT_EQ(faultOf("[dependencies]\nfmt = \"10.2.1\"\n"),
              R"(scrap.toml:5:7: error: dependencies.fmt: is kept for the name and version of an official registry; write the dependency with git, url or path, such as { git = "<repository>", tag = "<tag>" }, { url = "<archive>", sha256 = "<hash>" } or { path = "<directory>" })");
}

/**
 * A key an entry does not take is reported with every key it takes, and one
 * a later version reads also with the advice to update scrap.
 */
TEST(DependencyParserTest, ReportsAKeyAnEntryDoesNotTake)
{
    EXPECT_EQ(faultOf("[dependencies]\ncli11 = { git = \"https://example.org/cli11.git\", tags = \"v2.5.0\" }\n"),
              "scrap.toml:5:57: error: dependencies.cli11.tags: unknown key; expected one of git tag branch rev url sha256 path public build libs cmake-args lib");
    EXPECT_EQ(faultOf("[dependencies]\ncli11 = { git = \"https://example.org/cli11.git\", features = [\"x\"] }\n"),
              "scrap.toml:5:61: error: dependencies.cli11.features: is not read by this version of scrap; update scrap to use it, or write one of git tag branch rev url sha256 path public build libs cmake-args lib");
    EXPECT_EQ(faultOf("[dependencies]\ncli11 = { path = \"../cli11\", version = \"2\" }\n"),
              "scrap.toml:5:40: error: dependencies.cli11.version: is not read by this version of scrap; update scrap to use it, or write one of git tag branch rev url sha256 path public build libs cmake-args lib");
}

/**
 * An entry names one source, and takes the keys of that source alone.
 */
TEST(DependencyParserTest, ReportsASourceAnEntryCannotName)
{
    EXPECT_EQ(faultOf("[dependencies]\na = { public = true }\n"), "scrap.toml:5:5: error: dependencies.a: names no source; write one of git, url, path");
    EXPECT_EQ(faultOf("[dependencies]\na = { git = \"g\", path = \"p\" }\n"),
              "scrap.toml:5:25: error: dependencies.a.path: is written with git; write one of git, url, path");
    EXPECT_EQ(faultOf("[dependencies]\na = { git = \"g\", tag = \"t\", rev = \"r\" }\n"),
              "scrap.toml:5:35: error: dependencies.a.rev: is written with tag; write one of tag, branch, rev");
    EXPECT_EQ(faultOf("[dependencies]\na = { path = \"p\", tag = \"t\" }\n"),
              "scrap.toml:5:25: error: dependencies.a.tag: is taken only by a dependency written with git");
    EXPECT_EQ(faultOf("[dependencies]\na = { git = \"g\", sha256 = \"s\" }\n"),
              "scrap.toml:5:27: error: dependencies.a.sha256: is taken only by a dependency written with url");
    EXPECT_EQ(faultOf("[dependencies]\na = { url = \"u\", sha256 = \"abc\" }\n"),
              "scrap.toml:5:27: error: dependencies.a.sha256: must be 64 hexadecimal digits");
    EXPECT_EQ(faultOf("[dependencies]\na = 1\n"), "scrap.toml:5:5: error: dependencies.a: must be a table that names one of git, url, path");
    const auto notATable = parseManifest("dependencies = 1\n" + PackageTable, ManifestName);
    ASSERT_FALSE(notATable.has_value());
    EXPECT_EQ(describe(notATable.error()), "scrap.toml:1:16: error: dependencies: must be a table");
    EXPECT_EQ(faultOf("[dependencies]\n\"a/b\" = { path = \"p\" }\n"), "scrap.toml:5:9: error: dependencies.a/b: must not contain a path separator");
    EXPECT_EQ(faultOf("[dependencies]\n\"\" = { path = \"p\" }\n"), "scrap.toml:5:6: error: dependencies: must not hold an empty name");
}

/**
 * rev takes the full id of a commit; a shorter one, and the name of a tag or
 * a branch, are reported with what to write.
 */
TEST(DependencyParserTest, ReportsARevThatIsNotAFullCommitId)
{
    const auto faultOfRev = [](const std::string& rev) {
        return faultOf("[dependencies]\na = { git = \"g\", rev = \"" + rev + "\" }\n");
    };
    const std::string fault = "scrap.toml:5:24: error: dependencies.a.rev: must be the full id of a commit, 40 or 64 hexadecimal digits, as git rev-parse prints it; name a tag with tag and a branch with branch";

    EXPECT_EQ(faultOfRev("0123abc"), fault);
    EXPECT_EQ(faultOfRev("v1.0"), fault);
    EXPECT_EQ(faultOfRev(std::string(40, 'g')), fault);
}

/**
 * A repository is named by a URL, as git@host:path or by an absolute path; a
 * relative one, which git would take from where it runs, points at path.
 */
TEST(DependencyParserTest, ReportsARepositoryNamedByARelativePath)
{
    const auto faultOfGit = [](const std::string& repository) {
        return faultOf("[dependencies]\na = { git = \"" + repository + "\" }\n");
    };
    const std::string fault = "scrap.toml:5:13: error: dependencies.a.git: must be the URL of a repository; write a directory of this machine with path";

    EXPECT_EQ(faultOfGit("../a"), fault);
    EXPECT_EQ(faultOfGit("a"), fault);
    EXPECT_EQ(faultOfGit("a/b:c"), fault);
    EXPECT_EQ(faultOfGit("~/a"), fault);
    for (const std::string repository : { "https://example.org/a.git", "git@example.org:a.git", "example.org:group/a", "/srv/a.git" }) {
        EXPECT_NE(faultOfGit(repository), fault) << repository;
    }
}

/**
 * What an entry says of how the dependency is built is checked as the
 * targets of the project are.
 */
TEST(DependencyParserTest, ReportsHowADependencyCannotBeBuilt)
{
    EXPECT_EQ(faultOf("[dependencies]\na = { path = \"p\", public = \"yes\" }\n"), "scrap.toml:5:28: error: dependencies.a.public: must be true or false");
    EXPECT_EQ(faultOf("[dependencies]\na = { path = \"p\", public = 1 }\n"), "scrap.toml:5:28: error: dependencies.a.public: must be true or false");
    EXPECT_EQ(faultOf("[dependencies]\na = { path = \"p\", build = \"meson\" }\n"),
              "scrap.toml:5:27: error: dependencies.a.build: unsupported way to build; expected \"cmake\"");
    EXPECT_EQ(faultOf("[dependencies.a]\npath = \"p\"\n[dependencies.a.lib]\nlink-flags = [\"-lm\"]\n"),
              "scrap.toml:7:14: error: dependencies.a.lib.link-flags: a static library is not linked; write it under dependencies.a.lib.public");
    EXPECT_EQ(faultOf("[dependencies.a]\npath = \"p\"\n[dependencies.a.lib]\nname = \"a\"\n"),
              "scrap.toml:7:8: error: dependencies.a.lib.name: unknown key; expected one of src include-dirs defines compile-flags c-compile-flags cpp-compile-flags public");
    EXPECT_EQ(faultOf("[dependencies.a]\npath = \"p\"\n[dependencies.a.lib]\nsrc = [\"../x.cc\"]\n"),
              "scrap.toml:7:8: error: dependencies.a.lib.src: must not leave the root of the dependency");
    EXPECT_EQ(faultOf("[dependencies.a]\npath = \"p\"\n[dependencies.a.lib]\ninclude-dirs = [\"/usr/include\"]\n"),
              "scrap.toml:7:17: error: dependencies.a.lib.include-dirs: must be relative to the root of the dependency");
    EXPECT_EQ(faultOf("[dependencies.a]\npath = \"p\"\n[dependencies.a.lib.public]\ninclude-dirs = [\"..\"]\n"),
              "scrap.toml:7:17: error: dependencies.a.lib.public.include-dirs: must not leave the root of the dependency");
    EXPECT_EQ(faultOf("[dependencies.a]\npath = \"p\"\nbuild = \"cmake\"\n[dependencies.a.lib]\nsrc = [\"x.cc\"]\n"),
              "scrap.toml:7:1: error: dependencies.a.lib: is not used, as build = \"cmake\" has CMake build the dependency; remove one of them");
    EXPECT_EQ(faultOf("[dependencies.a]\npath = \"p\"\nlibs = [\"a\"]\n[dependencies.a.lib]\nsrc = [\"x.cc\"]\n"),
              "scrap.toml:6:8: error: dependencies.a.libs: is not used, as scrap builds the dependency from dependencies.a.lib; remove one of them");
    EXPECT_EQ(faultOf("[dependencies.a]\npath = \"p\"\ncmake-args = [\"-DX=1\"]\n[dependencies.a.lib]\nsrc = [\"x.cc\"]\n"),
              "scrap.toml:6:14: error: dependencies.a.cmake-args: is not used, as scrap builds the dependency from dependencies.a.lib; remove one of them");
}
