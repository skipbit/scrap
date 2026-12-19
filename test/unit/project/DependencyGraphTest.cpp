#include "project/DependencyGraph.h"

#include "project/LanguageStandard.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"
#include "project/ManifestParser.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

using namespace scrap::Project;
using scrap::TestSupport::TempDirectory;

namespace {

/**
 * Write, at @p directory below @p workspace, a project named @p name that
 * builds a library and declares @p dependencies.
 */
void writeLibrary(const TempDirectory& workspace, const std::string& directory, const std::string& name, const std::string& dependencies = {})
{
    std::string manifest = "[package]\nname = \"";
    manifest += name;
    manifest += "\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"";
    manifest += name;
    manifest += "\"\n\n";
    manifest += dependencies;
    workspace.writeFile(directory + "/scrap.toml", manifest);
}

/// The URL the tests fetch a dependency from.
constexpr std::string_view UrlOfA = "https://example.org/a.tar.gz";

/// The SHA-256 the tests give the archive at UrlOfA.
const std::string HashOfA(64, 'a');

/**
 * What obtains no commit, failing the test that asks it for one.
 */
CommitObtainer obtainsNoCommit()
{
    return [](const DependencyRequest& request, const GitSource& /*source*/) -> std::expected<StoredCommit, SourceNotObtained> {
        ADD_FAILURE() << "fetched " << request.name;
        return std::unexpected(SourceNotObtained{});
    };
}

/**
 * Archives unpacked below a workspace, and how many times one was obtained.
 */
struct FakeArchives {
    std::map<std::string, UnpackedArchive, std::less<>> byUrl;
    int obtained = 0;

    /**
     * What obtains each archive of byUrl, and fails for any other.
     */
    SourceObtainers obtainer()
    {
        return { .archive = archiveObtainer(), .commit = obtainsNoCommit() };
    }

private:
    ArchiveObtainer archiveObtainer()
    {
        return [this](const DependencyRequest& /*request*/, const UrlSource& source) -> std::expected<UnpackedArchive, SourceNotObtained> {
            ++obtained;
            const auto found = byUrl.find(source.url);
            if (found == byUrl.end()) {
                return std::unexpected(SourceNotObtained{ .step = ObtainStep::Fetch, .reason = "not found", .note = {}, .hint = "hint: check the url\n" });
            }
            return found->second;
        };
    }
};

/**
 * What obtains no archive and no commit, failing the test that asks it for
 * one.
 */
SourceObtainers obtainsNothing()
{
    return { .archive = [](const DependencyRequest& request, const UrlSource& /*source*/) -> std::expected<UnpackedArchive, SourceNotObtained> {
        ADD_FAILURE() << "fetched " << request.name;
        return std::unexpected(SourceNotObtained{});
    },
             .commit = obtainsNoCommit() };
}

/// The repository the tests fetch a dependency from.
constexpr std::string_view RepositoryOfA = "https://example.org/a.git";

/// The commit the tests give every tag and branch of RepositoryOfA.
const std::string CommitOfA(40, 'a');

/**
 * What obtains, for RepositoryOfA, the directory store/a below
 * @p workspace, counting in @p obtained.
 */
SourceObtainers commitsOfA(const TempDirectory& workspace, int& obtained)
{
    SourceObtainers obtainers = obtainsNothing();
    obtainers.commit = [&workspace, &obtained](const DependencyRequest& /*request*/, const GitSource& source) -> std::expected<StoredCommit, SourceNotObtained> {
        ++obtained;
        if (source.repository != RepositoryOfA) {
            return std::unexpected(SourceNotObtained{ .step = ObtainStep::Fetch, .reason = "not found", .note = {}, .hint = {} });
        }
        return StoredCommit{ .root = workspace.path() / "store/a", .commit = CommitOfA };
    };
    return obtainers;
}

/**
 * The declaration of a, at @p point of RepositoryOfA.
 */
std::string gitA(const std::string& point)
{
    return "a = { git = \"" + std::string{ RepositoryOfA } + "\"" + point + " }\n";
}

/**
 * The URL of @p request, or nothing when it has none.
 */
std::string urlOf(const DependencyRequest& request)
{
    const auto* url = request.remote.has_value() ? std::get_if<UrlSource>(&*request.remote) : nullptr;
    return (url != nullptr) ? url->url : std::string{};
}

/**
 * The graph of the project at @p directory below @p workspace, fetching with
 * @p obtainers.
 */
std::expected<DependencyGraph, DependencyGraphError> graphOf(const TempDirectory& workspace, const std::string& directory, const SourceObtainers& obtainers = obtainsNothing())
{
    const std::filesystem::path root = workspace.path() / directory;
    const auto manifest = loadManifest(root / "scrap.toml");
    EXPECT_TRUE(manifest.has_value()) << describe(manifest.error());
    return resolveDependencyGraph(root, *manifest, obtainers);
}

/**
 * Archives that hold, at UrlOfA, the directory store/a below @p workspace.
 */
FakeArchives archivesOfA(const TempDirectory& workspace)
{
    FakeArchives archives;
    archives.byUrl.emplace(UrlOfA, UnpackedArchive{ .root = workspace.path() / "store/a", .sha256 = HashOfA });
    return archives;
}

/**
 * The declaration of a, fetched from UrlOfA, with @p rest added to it.
 */
std::string fetchedA(const std::string& rest = {})
{
    return "a = { url = \"" + std::string{ UrlOfA } + "\"" + rest + " }\n";
}

/**
 * The names of the dependencies of @p graph, in its order.
 */
std::vector<std::string> namesOf(const DependencyGraph& graph)
{
    std::vector<std::string> names;
    names.reserve(graph.dependencies.size());
    for (const ResolvedDependency& dependency : graph.dependencies) {
        names.push_back(dependency.name);
    }
    return names;
}

}  // namespace

/**
 * Each dependency comes after those it uses, once however many use it, and
 * its root is where it is from the project root.
 */
TEST(DependencyGraphTest, ListsEachDependencyAfterThoseItUses)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\na = { path = \"../a\" }\nb = { path = \"../b\" }\n");
    writeLibrary(workspace, "a", "a", "[dependencies]\nb = { path = \"../b\" }\n");
    writeLibrary(workspace, "b", "b");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value());
    EXPECT_EQ(namesOf(*graph), (std::vector<std::string>{ "b", "a" }));
    EXPECT_EQ(graph->dependencies[0].root, std::filesystem::path{ "../b" });
    EXPECT_EQ(graph->dependencies[1].root, std::filesystem::path{ "../a" });
}

/**
 * A dependency carries the one library its project builds.
 */
TEST(DependencyGraphTest, CarriesTheLibraryOfEachDependency)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\na = { path = \"../a\" }\n");
    writeLibrary(workspace, "a", "a");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value());
    ASSERT_EQ(graph->dependencies.size(), 1U);
    EXPECT_EQ(graph->dependencies[0].library.kind, TargetKind::Library);
    EXPECT_EQ(graph->dependencies[0].library.name, "a");
}

/**
 * A dependency carries what its build reads from its manifest: every
 * target, the dependencies it declares and its standards.
 */
TEST(DependencyGraphTest, CarriesWhatTheBuildOfEachDependencyReads)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\na = { path = \"../a\" }\n");
    workspace.writeFile("a/scrap.toml",
                        "[package]\nname = \"a\"\nversion = \"0.1.0\"\nstd = \"20\"\nc-std = \"11\"\n\n"
                        "[[lib]]\nname = \"a\"\n\n[[bin]]\nname = \"tool\"\nsrc = \"src/tool.cpp\"\n\n"
                        "[dependencies]\nb = { path = \"../b\" }\n");
    writeLibrary(workspace, "b", "b");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value());
    ASSERT_EQ(graph->dependencies.size(), 2U);
    const ResolvedDependency& dependency = graph->dependencies[1];
    ASSERT_EQ(dependency.targets.size(), 2U);
    EXPECT_TRUE(std::ranges::contains(dependency.targets, "a", &Target::name));
    EXPECT_TRUE(std::ranges::contains(dependency.targets, "tool", &Target::name));
    ASSERT_EQ(dependency.dependencies.size(), 1U);
    EXPECT_EQ(dependency.dependencies[0].name, "b");
    EXPECT_EQ(dependency.standard, LanguageStandard::Cxx20);
    EXPECT_EQ(dependency.cStandard, CStandard::C11);
    EXPECT_FALSE(dependency.takesStandardsOfDeclarer);
}

/**
 * A dependency with a definition is built from it as a library named after
 * the dependency, at the standards of the project that declares it and with
 * no dependencies.
 */
TEST(DependencyGraphTest, BuildsADependencyFromItsDefinition)
{
    const TempDirectory workspace;
    workspace.writeFile("app/scrap.toml",
                        "[package]\nname = \"app\"\nversion = \"0.1.0\"\nstd = \"20\"\nc-std = \"11\"\n\n[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
                        "[dependencies.up]\npath = \"../upstream\"\n"
                        "[dependencies.up.lib]\nsrc = [\"src/all.cc\"]\ninclude-dirs = [\"private\"]\n"
                        "[dependencies.up.lib.public]\ninclude-dirs = [\"include\"]\n");
    workspace.writeFile("upstream/src/all.cc", "");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value()) << graph.error().index();
    ASSERT_EQ(graph->dependencies.size(), 1U);
    const ResolvedDependency& dependency = graph->dependencies[0];
    EXPECT_EQ(dependency.name, "up");
    EXPECT_EQ(dependency.root, std::filesystem::path{ "../upstream" });
    EXPECT_EQ(dependency.library.kind, TargetKind::Library);
    EXPECT_EQ(dependency.library.name, "up");
    EXPECT_EQ(dependency.library.settings.includeDirectories, (std::vector<std::filesystem::path>{ "private" }));
    EXPECT_EQ(dependency.library.publicSettings.includeDirectories, (std::vector<std::filesystem::path>{ "include" }));
    EXPECT_EQ(dependency.listedSources, (std::vector<std::filesystem::path>{ "src/all.cc" }));
    EXPECT_TRUE(dependency.targets.empty());
    EXPECT_TRUE(dependency.dependencies.empty());
    EXPECT_EQ(dependency.standard, LanguageStandard::Cxx20);
    EXPECT_EQ(dependency.cStandard, CStandard::C11);
    EXPECT_TRUE(dependency.takesStandardsOfDeclarer);
}

/**
 * A definition a dependency declares is built at the standards of that
 * dependency, not of the project.
 */
TEST(DependencyGraphTest, BuildsADefinitionAtTheStandardsOfTheDependencyThatDeclaresIt)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\nmid = { path = \"../mid\" }\n");
    workspace.writeFile("mid/scrap.toml",
                        "[package]\nname = \"mid\"\nversion = \"0.1.0\"\nstd = \"17\"\nc-std = \"11\"\n\n[[lib]]\nname = \"mid\"\n\n"
                        "[dependencies.leaf]\npath = \"../leaf\"\n[dependencies.leaf.lib]\nsrc = [\"leaf.cc\"]\n");
    workspace.writeFile("leaf/leaf.cc", "");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value()) << graph.error().index();
    ASSERT_EQ(namesOf(*graph), (std::vector<std::string>{ "leaf", "mid" }));
    const ResolvedDependency& leaf = graph->dependencies[0];
    EXPECT_EQ(leaf.root, std::filesystem::path{ "../leaf" });
    EXPECT_EQ(leaf.standard, LanguageStandard::Cxx17);
    EXPECT_EQ(leaf.cStandard, CStandard::C11);
    EXPECT_TRUE(leaf.takesStandardsOfDeclarer);
}

/**
 * A manifest beside a definition is read for its name alone: its standards
 * and dependencies are not taken, and another name is reported.
 */
TEST(DependencyGraphTest, ReadsAManifestBesideADefinitionForItsNameAlone)
{
    const TempDirectory workspace;
    const std::string definition = "[dependencies.a.lib]\nsrc = [\"src/a.cpp\"]\n";
    writeLibrary(workspace, "app", "app", "[dependencies.a]\npath = \"../a\"\n" + definition);
    workspace.writeFile("a/scrap.toml",
                        "[package]\nname = \"a\"\nversion = \"0.1.0\"\nstd = \"17\"\n\n[[lib]]\nname = \"liba\"\n\n"
                        "[dependencies]\nmissing = { path = \"../missing\" }\n");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value()) << graph.error().index();
    ASSERT_EQ(graph->dependencies.size(), 1U);
    EXPECT_EQ(graph->dependencies[0].library.name, "a");
    EXPECT_TRUE(graph->dependencies[0].dependencies.empty());
    EXPECT_EQ(graph->dependencies[0].standard, LanguageStandard::Cxx23);

    writeLibrary(workspace, "app", "app", "[dependencies.other]\npath = \"../a\"\n[dependencies.other.lib]\nsrc = [\"src/a.cpp\"]\n");
    const auto renamed = graphOf(workspace, "app");

    ASSERT_FALSE(renamed.has_value());
    const auto* named = std::get_if<DependencyNamedOtherwise>(&renamed.error());
    ASSERT_NE(named, nullptr) << renamed.error().index();
    EXPECT_EQ(named->request.name, "other");
    EXPECT_EQ(named->packageName, "a");
}

/**
 * A manifest beside a definition that this version cannot read as a project
 * still gives its name; one that is not TOML is reported.
 */
TEST(DependencyGraphTest, TakesTheNameOfAManifestBesideADefinitionItCannotReadOtherwise)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies.a]\npath = \"../a\"\n[dependencies.a.lib]\nsrc = [\"src/a.cpp\"]\n");
    workspace.writeFile("a/scrap.toml", "[package]\nname = \"a\"\nstd = \"99\"\n\n[newer-table]\nkey = 1\n");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value()) << graph.error().index();
    ASSERT_EQ(namesOf(*graph), (std::vector<std::string>{ "a" }));

    workspace.writeFile("a/scrap.toml", "[package\n");
    const auto broken = graphOf(workspace, "app");

    ASSERT_FALSE(broken.has_value());
    const auto* invalid = std::get_if<DependencyManifestInvalid>(&broken.error());
    ASSERT_NE(invalid, nullptr) << broken.error().index();
    EXPECT_EQ(invalid->request.name, "a");
}

/**
 * A definition still needs the directory it is applied to.
 */
TEST(DependencyGraphTest, ReportsADefinitionWithoutItsDirectory)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies.a]\npath = \"../a\"\n[dependencies.a.lib]\nsrc = [\"src/a.cpp\"]\n");

    const auto graph = graphOf(workspace, "app");

    ASSERT_FALSE(graph.has_value());
    const auto* unreadable = std::get_if<DependencyUnreadable>(&graph.error());
    ASSERT_NE(unreadable, nullptr) << graph.error().index();
    EXPECT_EQ(unreadable->request.name, "a");
}

/**
 * A path is taken against the project that declares it, and an absolute
 * one as it is.
 */
TEST(DependencyGraphTest, TakesAPathAgainstTheProjectThatDeclaresIt)
{
    const TempDirectory workspace;
    const std::filesystem::path absolute = workspace.path() / "libs" / "core";
    writeLibrary(workspace, "app", "app", "[dependencies]\na = { path = \"../libs/a\" }\n");
    writeLibrary(workspace, "libs/a", "a", "[dependencies]\ncore = { path = \"" + absolute.generic_string() + "\" }\n");
    writeLibrary(workspace, "libs/core", "core");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value());
    EXPECT_EQ(namesOf(*graph), (std::vector<std::string>{ "core", "a" }));
    EXPECT_EQ(graph->dependencies[0].root, absolute);
    EXPECT_EQ(graph->dependencies[1].root, std::filesystem::path{ "../libs/a" });
}

/**
 * A project without dependencies has an empty graph.
 */
TEST(DependencyGraphTest, ResolvesNoDependencyOfAProjectWithoutAny)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value());
    EXPECT_TRUE(graph->dependencies.empty());
}

/**
 * A dependency whose package name is not the name it is asked for by is
 * reported with both names.
 */
TEST(DependencyGraphTest, ReportsADependencyNamedOtherwise)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\nmylib2 = { path = \"../mylib\" }\n");
    writeLibrary(workspace, "mylib", "mylib");

    const auto graph = graphOf(workspace, "app");

    ASSERT_FALSE(graph.has_value());
    const auto* named = std::get_if<DependencyNamedOtherwise>(&graph.error());
    ASSERT_NE(named, nullptr);
    EXPECT_EQ(named->request.name, "mylib2");
    EXPECT_EQ(named->request.requiredBy, "app");
    EXPECT_EQ(named->request.path, std::filesystem::path{ "../mylib" });
    EXPECT_EQ(named->packageName, "mylib");
}

/**
 * One name asked for at two places is reported with both requests.
 */
TEST(DependencyGraphTest, ReportsANameAskedForAtTwoPlaces)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\nx = { path = \"../x\" }\ny = { path = \"../y\" }\n");
    writeLibrary(workspace, "x", "x", "[dependencies]\nz = { path = \"../z1\" }\n");
    writeLibrary(workspace, "y", "y", "[dependencies]\nz = { path = \"../z2\" }\n");
    writeLibrary(workspace, "z1", "z");
    writeLibrary(workspace, "z2", "z");

    const auto graph = graphOf(workspace, "app");

    ASSERT_FALSE(graph.has_value());
    const auto* conflict = std::get_if<DependencyConflict>(&graph.error());
    ASSERT_NE(conflict, nullptr);
    EXPECT_EQ(conflict->first.requiredBy, "x");
    EXPECT_EQ(conflict->first.path, std::filesystem::path{ "../z1" });
    EXPECT_EQ(conflict->second.requiredBy, "y");
    EXPECT_EQ(conflict->second.path, std::filesystem::path{ "../z2" });
}

/**
 * A dependency declared with a definition and without one is reported with
 * both requests, whichever is read first.
 */
TEST(DependencyGraphTest, ReportsADependencyDeclaredWithAndWithoutADefinition)
{
    for (const std::string mid : { "a", "z" }) {
        SCOPED_TRACE(mid);
        const TempDirectory workspace;
        writeLibrary(workspace,
                     "app",
                     "app",
                     "[dependencies." + mid + "]\npath = \"../" + mid + "\"\n[dependencies.x]\npath = \"../x\"\n[dependencies.x.lib]\nsrc = [\"x.cc\"]\n");
        writeLibrary(workspace, mid, mid, "[dependencies]\nx = { path = \"../x\" }\n");
        writeLibrary(workspace, "x", "x");

        const auto graph = graphOf(workspace, "app");

        ASSERT_FALSE(graph.has_value());
        const auto* twoWays = std::get_if<DependencyBuiltTwoWays>(&graph.error());
        ASSERT_NE(twoWays, nullptr) << graph.error().index();
        EXPECT_EQ(twoWays->first.requiredBy, mid < "x" ? mid : "app");
        EXPECT_EQ(twoWays->second.requiredBy, mid < "x" ? "app" : mid);
        EXPECT_EQ(twoWays->second.path, std::filesystem::path{ "../x" });
    }
}

/**
 * Two definitions of one dependency that list other sources are reported.
 */
TEST(DependencyGraphTest, ReportsTwoDefinitionsOfADependency)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies.mid]\npath = \"../mid\"\n[dependencies.x]\npath = \"../x\"\n[dependencies.x.lib]\nsrc = [\"x.cc\"]\n");
    writeLibrary(workspace, "mid", "mid", "[dependencies.x]\npath = \"../x\"\n[dependencies.x.lib]\nsrc = [\"y.cc\"]\n");
    workspace.writeFile("x/x.cc", "");

    const auto graph = graphOf(workspace, "app");

    ASSERT_FALSE(graph.has_value());
    const auto* twoWays = std::get_if<DependencyBuiltTwoWays>(&graph.error());
    ASSERT_NE(twoWays, nullptr) << graph.error().index();
    EXPECT_EQ(twoWays->first.requiredBy, "mid");
    EXPECT_EQ(twoWays->second.requiredBy, "app");
}

/**
 * One definition declared by projects of other standards is reported, as it
 * would be built at each.
 */
TEST(DependencyGraphTest, ReportsADefinitionDeclaredByProjectsOfOtherStandards)
{
    const TempDirectory workspace;
    const std::string x = "[dependencies.x]\npath = \"../x\"\n[dependencies.x.lib]\nsrc = [\"x.cc\"]\n";
    workspace.writeFile("app/scrap.toml",
                        "[package]\nname = \"app\"\nversion = \"0.1.0\"\nstd = \"26\"\n\n[[lib]]\nname = \"app\"\n\n"
                        "[dependencies.mid]\npath = \"../mid\"\n"
                            + x);
    workspace.writeFile("mid/scrap.toml", "[package]\nname = \"mid\"\nversion = \"0.1.0\"\nstd = \"17\"\n\n[[lib]]\nname = \"mid\"\n\n" + x);
    workspace.writeFile("x/x.cc", "");

    const auto graph = graphOf(workspace, "app");

    ASSERT_FALSE(graph.has_value());
    const auto* twoWays = std::get_if<DependencyBuiltTwoWays>(&graph.error());
    ASSERT_NE(twoWays, nullptr) << graph.error().index();
    EXPECT_EQ(twoWays->first.requiredBy, "mid");
    EXPECT_EQ(twoWays->second.requiredBy, "app");
}

/**
 * libs and cmake-args written for a scrap project are reported, as only a
 * build by CMake uses them.
 */
TEST(DependencyGraphTest, ReportsCmakeKeysOfAScrapProject)
{
    for (const std::string keys : { "libs = [\"x\"]", "cmake-args = [\"-DX=1\"]" }) {
        SCOPED_TRACE(keys);
        const TempDirectory workspace;
        writeLibrary(workspace, "app", "app", "[dependencies]\nx = { path = \"../x\", " + keys + " }\n");
        writeLibrary(workspace, "x", "x");

        const auto graph = graphOf(workspace, "app");

        ASSERT_FALSE(graph.has_value());
        const auto* unused = std::get_if<DependencyCmakeKeysUnused>(&graph.error());
        ASSERT_NE(unused, nullptr) << graph.error().index();
        EXPECT_EQ(unused->request.name, "x");
        EXPECT_EQ(unused->request.requiredBy, "app");
    }
}

/**
 * A dependency declared again with other libs or cmake-args is reported with
 * both requests.
 */
TEST(DependencyGraphTest, ReportsADependencyDeclaredWithOtherCmakeKeys)
{
    for (const std::string keys : { "libs = [\"x\"]", "cmake-args = [\"-DX=1\"]" }) {
        SCOPED_TRACE(keys);
        const TempDirectory workspace;
        writeLibrary(workspace, "app", "app", "[dependencies]\nmid = { path = \"../mid\" }\nx = { path = \"../x\", " + keys + " }\n");
        writeLibrary(workspace, "mid", "mid", "[dependencies]\nx = { path = \"../x\" }\n");
        writeLibrary(workspace, "x", "x");

        const auto graph = graphOf(workspace, "app");

        ASSERT_FALSE(graph.has_value());
        const auto* twoWays = std::get_if<DependencyBuiltTwoWays>(&graph.error());
        ASSERT_NE(twoWays, nullptr) << graph.error().index();
        EXPECT_EQ(twoWays->first.requiredBy, "mid");
        EXPECT_EQ(twoWays->second.requiredBy, "app");
    }
}

/**
 * One definition declared twice at the same standards is read once.
 */
TEST(DependencyGraphTest, TakesADefinitionDeclaredTheSameWayTwice)
{
    const TempDirectory workspace;
    const std::string x = "[dependencies.x]\npath = \"../x\"\n[dependencies.x.lib]\nsrc = [\"x.cc\"]\n";
    writeLibrary(workspace, "app", "app", "[dependencies.mid]\npath = \"../mid\"\n" + x);
    writeLibrary(workspace, "mid", "mid", x);
    workspace.writeFile("x/x.cc", "");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value()) << graph.error().index();
    EXPECT_EQ(namesOf(*graph), (std::vector<std::string>{ "x", "mid" }));
}

/**
 * A dependency that leads back to a project that uses it is reported with
 * the projects of the cycle, the project itself among them.
 */
TEST(DependencyGraphTest, ReportsACycle)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\na = { path = \"../a\" }\n");
    writeLibrary(workspace, "a", "a", "[dependencies]\nb = { path = \"../b\" }\n");
    writeLibrary(workspace, "b", "b", "[dependencies]\na = { path = \"../a\" }\n");
    writeLibrary(workspace, "self", "self", "[dependencies]\nc = { path = \"../c\" }\n");
    writeLibrary(workspace, "c", "c", "[dependencies]\nself = { path = \"../self\" }\n");

    const auto between = graphOf(workspace, "app");
    ASSERT_FALSE(between.has_value());
    const auto* cycle = std::get_if<DependencyCycle>(&between.error());
    ASSERT_NE(cycle, nullptr);
    EXPECT_EQ(cycle->names, (std::vector<std::string>{ "a", "b", "a" }));

    const auto back = graphOf(workspace, "self");
    ASSERT_FALSE(back.has_value());
    const auto* toItself = std::get_if<DependencyCycle>(&back.error());
    ASSERT_NE(toItself, nullptr);
    EXPECT_EQ(toItself->names, (std::vector<std::string>{ "self", "c", "self" }));
}

/**
 * A directory that is not there, one without anything that says how to
 * build it, and a project that builds no library or more than one are each
 * reported.
 */
TEST(DependencyGraphTest, ReportsADependencyItCannotBuild)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\nmissing = { path = \"../missing\" }\n");
    writeLibrary(workspace, "bare", "bare", "[dependencies]\nheaders = { path = \"../headers\" }\n");
    workspace.writeFile("headers/include/headers.h", "");
    writeLibrary(workspace, "tool", "tool", "[dependencies]\nrunner = { path = \"../runner\" }\n");
    workspace.writeFile("runner/scrap.toml", "[package]\nname = \"runner\"\nversion = \"0.1.0\"\n\n[[bin]]\nname = \"runner\"\nsrc = \"src/main.cpp\"\n");
    writeLibrary(workspace, "broken", "broken", "[dependencies]\nbad = { path = \"../bad\" }\n");
    writeLibrary(workspace, "pair", "pair", "[dependencies]\ntwo = { path = \"../two\" }\n");
    workspace.writeFile("two/scrap.toml", "[package]\nname = \"two\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"one\"\n\n[[lib]]\nname = \"other\"\n");
    workspace.writeFile("bad/scrap.toml", "[package]\nname = \"bad\"\n");

    const auto missing = graphOf(workspace, "app");
    ASSERT_FALSE(missing.has_value());
    EXPECT_TRUE(std::holds_alternative<DependencyUnreadable>(missing.error()));

    const auto bare = graphOf(workspace, "bare");
    ASSERT_FALSE(bare.has_value());
    EXPECT_TRUE(std::holds_alternative<DependencyWithoutBuild>(bare.error()));

    const auto tool = graphOf(workspace, "tool");
    ASSERT_FALSE(tool.has_value());
    EXPECT_TRUE(std::holds_alternative<DependencyWithoutLibrary>(tool.error()));

    const auto pair = graphOf(workspace, "pair");
    ASSERT_FALSE(pair.has_value());
    EXPECT_TRUE(std::holds_alternative<DependencyWithSeveralLibraries>(pair.error()));

    const auto broken = graphOf(workspace, "broken");
    ASSERT_FALSE(broken.has_value());
    const auto* invalid = std::get_if<DependencyManifestInvalid>(&broken.error());
    ASSERT_NE(invalid, nullptr);
    EXPECT_EQ(invalid->error.key, "package.version");
}

/**
 * A scrap.toml or a CMakeLists.txt that cannot be looked at is reported with
 * the reason the system gave, rather than as a directory without anything
 * to build.
 */
TEST(DependencyGraphTest, ReportsADependencyWhoseBuildFileCannotBeLookedAt)
{
    for (const std::string_view file : { "scrap.toml", "CMakeLists.txt" }) {
        const TempDirectory workspace;
        writeLibrary(workspace, "app", "app", "[dependencies]\nmylib = { path = \"../mylib\" }\n");
        const std::filesystem::path looping = workspace.makeDirectory("mylib") / file;
        std::error_code ec;
        std::filesystem::create_symlink(looping, looping, ec);
        if (ec) {
            GTEST_SKIP() << "the file system cannot hold a symbolic link: " << ec.message();
        }

        const auto graph = graphOf(workspace, "app");

        ASSERT_FALSE(graph.has_value()) << file;
        const auto* unreadable = std::get_if<DependencyUnreadable>(&graph.error());
        ASSERT_NE(unreadable, nullptr) << file;
        EXPECT_EQ(unreadable->request.name, "mylib");
        EXPECT_FALSE(unreadable->reason.empty()) << file;
    }
}

/**
 * A directory with a CMakeLists.txt and no scrap.toml is built with CMake, as
 * is a scrap project whose declaration asks for it, with what the declaration
 * says of the build and nothing of the manifest.
 */
TEST(DependencyGraphTest, ReadsADependencyThatCmakeBuilds)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\nplain = { path = \"../plain\" }\nboth = { path = \"../both\", build = \"cmake\", libs = [\"b\", \"a\"], cmake-args = [\"-DX=1\"] }\n");
    workspace.writeFile("plain/CMakeLists.txt", "");
    writeLibrary(workspace, "both", "both", "[dependencies]\nmissing = { path = \"../missing\" }\n");
    workspace.writeFile("both/CMakeLists.txt", "");

    const auto graph = graphOf(workspace, "app");

    ASSERT_TRUE(graph.has_value()) << graph.error().index();
    ASSERT_EQ(graph->dependencies.size(), 2);
    const ResolvedDependency& both = *std::ranges::find(graph->dependencies, "both", &ResolvedDependency::name);
    const ResolvedDependency& plain = *std::ranges::find(graph->dependencies, "plain", &ResolvedDependency::name);
    ASSERT_TRUE(both.cmake.has_value());
    EXPECT_EQ(both.cmake->libraries, (std::vector<std::string>{ "b", "a" }));
    EXPECT_EQ(both.cmake->arguments, (std::vector<std::string>{ "-DX=1" }));
    EXPECT_EQ(both.library.name, "both");
    EXPECT_TRUE(both.targets.empty());
    EXPECT_TRUE(both.dependencies.empty());
    ASSERT_TRUE(plain.cmake.has_value());
    EXPECT_TRUE(plain.cmake->libraries.empty());
    EXPECT_TRUE(plain.cmake->arguments.empty());
}

/**
 * A dependency declared to be built with CMake is reported when it has no
 * CMakeLists.txt, and when its manifest has another name.
 */
TEST(DependencyGraphTest, ReportsADependencyThatCmakeCannotBuild)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\nx = { path = \"../x\", build = \"cmake\" }\n");
    writeLibrary(workspace, "x", "x");

    const auto without = graphOf(workspace, "app");
    ASSERT_FALSE(without.has_value());
    const auto* noLists = std::get_if<DependencyWithoutCmakeLists>(&without.error());
    ASSERT_NE(noLists, nullptr) << without.error().index();
    EXPECT_EQ(noLists->request.name, "x");

    workspace.writeFile("x/CMakeLists.txt", "");
    writeLibrary(workspace, "x", "other");
    const auto named = graphOf(workspace, "app");
    ASSERT_FALSE(named.has_value());
    EXPECT_TRUE(std::holds_alternative<DependencyNamedOtherwise>(named.error())) << named.error().index();
}

/**
 * A dependency without a scrap.toml is built with CMake whether or not a
 * declaration says so, so two that differ in that alone are taken as one,
 * whichever comes first.
 */
TEST(DependencyGraphTest, TakesADependencyOnlyCmakeCanBuildDeclaredWithAndWithoutSayingSo)
{
    const std::string said = "x = { path = \"../x\", build = \"cmake\", libs = [\"x\"] }\n";
    const std::string unsaid = "x = { path = \"../x\", libs = [\"x\"] }\n";
    for (const auto& [first, second] : { std::pair{ said, unsaid }, std::pair{ unsaid, said } }) {
        SCOPED_TRACE(first);
        const TempDirectory workspace;
        writeLibrary(workspace, "app", "app", "[dependencies]\nmid = { path = \"../mid\" }\n" + second);
        writeLibrary(workspace, "mid", "mid", "[dependencies]\n" + first);
        workspace.writeFile("x/CMakeLists.txt", "");

        const auto graph = graphOf(workspace, "app");

        ASSERT_TRUE(graph.has_value()) << graph.error().index();
        EXPECT_EQ(namesOf(*graph), (std::vector<std::string>{ "x", "mid" }));
    }
}

/**
 * A dependency declared to be built with CMake in one project and left to its
 * scrap.toml in another is reported with both requests.
 */
TEST(DependencyGraphTest, ReportsADependencyBuiltWithCmakeInOneProjectAlone)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\nmid = { path = \"../mid\" }\nx = { path = \"../x\", build = \"cmake\" }\n");
    writeLibrary(workspace, "mid", "mid", "[dependencies]\nx = { path = \"../x\" }\n");
    writeLibrary(workspace, "x", "x");
    workspace.writeFile("x/CMakeLists.txt", "");

    const auto graph = graphOf(workspace, "app");

    ASSERT_FALSE(graph.has_value());
    const auto* twoWays = std::get_if<DependencyBuiltTwoWays>(&graph.error());
    ASSERT_NE(twoWays, nullptr) << graph.error().index();
    EXPECT_EQ(twoWays->first.requiredBy, "mid");
    EXPECT_EQ(twoWays->second.requiredBy, "app");
}

/**
 * A fetched dependency is read at the root its archive is unpacked at, and
 * carries the archive.
 */
TEST(DependencyGraphTest, ReadsAFetchedDependencyWhereItIsUnpacked)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA());
    writeLibrary(workspace, "store/a", "a");
    FakeArchives archives = archivesOfA(workspace);

    const auto graph = graphOf(workspace, "app", archives.obtainer());

    ASSERT_TRUE(graph.has_value());
    ASSERT_EQ(namesOf(*graph), (std::vector<std::string>{ "a" }));
    const ResolvedDependency& a = graph->dependencies[0];
    EXPECT_EQ(a.root, workspace.path() / "store/a");
    ASSERT_TRUE(a.fetched.has_value());
    const auto* archive = std::get_if<FetchedArchive>(&*a.fetched);
    ASSERT_NE(archive, nullptr);
    EXPECT_EQ(archive->url, UrlOfA);
    EXPECT_EQ(archive->sha256, HashOfA);
}

/**
 * A path a fetched dependency declares is taken against where it is
 * unpacked.
 */
TEST(DependencyGraphTest, TakesAPathOfAFetchedDependencyAgainstItsRoot)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA());
    writeLibrary(workspace, "store/a", "a", "[dependencies]\nb = { path = \"vendor/b\" }\n");
    writeLibrary(workspace, "store/a/vendor/b", "b");
    FakeArchives archives = archivesOfA(workspace);

    const auto graph = graphOf(workspace, "app", archives.obtainer());

    ASSERT_TRUE(graph.has_value());
    ASSERT_EQ(namesOf(*graph), (std::vector<std::string>{ "b", "a" }));
    EXPECT_EQ(graph->dependencies[0].root, workspace.path() / "store/a/vendor/b");
    EXPECT_FALSE(graph->dependencies[0].fetched.has_value());
}

/**
 * A path a fetched dependency declares, and one that declares in turn, is a
 * part of the fetched dependency; neither the fetched dependency nor a path
 * of the project is.
 */
TEST(DependencyGraphTest, MarksAPathInsideAFetchedDependencyAsPartOfIt)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA() + "m = { path = \"../m\" }\n");
    writeLibrary(workspace, "m", "m");
    writeLibrary(workspace, "store/a", "a", "[dependencies]\nb = { path = \"vendor/b\" }\n");
    writeLibrary(workspace, "store/a/vendor/b", "b", "[dependencies]\nc = { path = \"../c\" }\n");
    writeLibrary(workspace, "store/a/vendor/c", "c");
    FakeArchives archives = archivesOfA(workspace);

    const auto graph = graphOf(workspace, "app", archives.obtainer());

    ASSERT_TRUE(graph.has_value());
    ASSERT_EQ(namesOf(*graph), (std::vector<std::string>{ "c", "b", "a", "m" }));
    EXPECT_EQ(graph->dependencies[0].partOf, "a");
    EXPECT_EQ(graph->dependencies[1].partOf, "a");
    EXPECT_FALSE(graph->dependencies[2].partOf.has_value());
    EXPECT_FALSE(graph->dependencies[3].partOf.has_value());
}

/**
 * A path outside the root of a fetched archive is reported with the fetched
 * dependency, from the fetched dependency or from one it holds, however its
 * directory is spelled and whether or not its name is known.
 */
TEST(DependencyGraphTest, ReportsAPathOutsideAFetchedDependency)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA());
    writeLibrary(workspace, "store/a/vendor/b", "b", "[dependencies]\nc = { path = \"../../../c\" }\n");
    writeLibrary(workspace, "store/c", "c");
    writeLibrary(workspace, "store/ab", "ab");
    const auto outsideOf = [&](const std::string& declared) {
        writeLibrary(workspace, "store/a", "a", "[dependencies]\n" + declared);
        FakeArchives archives = archivesOfA(workspace);
        const auto graph = graphOf(workspace, "app", archives.obtainer());
        const auto* outside = graph.has_value() ? nullptr : std::get_if<DependencyOutsideFetched>(&graph.error());
        EXPECT_NE(outside, nullptr) << declared;
        return (outside != nullptr) ? *outside : DependencyOutsideFetched{};
    };

    const DependencyOutsideFetched ofA = outsideOf("c = { path = \"../c\" }\n");
    EXPECT_EQ(ofA.request.name, "c");
    EXPECT_EQ(ofA.request.requiredBy, "a");
    EXPECT_EQ(ofA.fetched, "a");
    EXPECT_EQ(ofA.fetchedRoot, workspace.path() / "store/a");
    const DependencyOutsideFetched ofB = outsideOf("b = { path = \"vendor/b\" }\n");
    EXPECT_EQ(ofB.request.requiredBy, "b");
    EXPECT_EQ(ofB.fetched, "a");
    EXPECT_EQ(outsideOf("ab = { path = \"../ab\" }\n").request.name, "ab");
    EXPECT_EQ(outsideOf("app = { path = \"../../app\" }\n").request.name, "app");
}

/**
 * A URL a fetched dependency declares is fetched on its own, not as a part
 * of the dependency that declares it.
 */
TEST(DependencyGraphTest, TakesAUrlOfAFetchedDependencyAsAFetchedDependency)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA());
    writeLibrary(workspace, "store/a", "a", "[dependencies]\nd = { url = \"https://example.org/d.tar.gz\" }\n");
    writeLibrary(workspace, "store/d", "d");
    FakeArchives archives = archivesOfA(workspace);
    archives.byUrl.emplace("https://example.org/d.tar.gz", UnpackedArchive{ .root = workspace.path() / "store/d", .sha256 = std::string(64, 'd') });

    const auto graph = graphOf(workspace, "app", archives.obtainer());

    ASSERT_TRUE(graph.has_value());
    ASSERT_EQ(namesOf(*graph), (std::vector<std::string>{ "d", "a" }));
    EXPECT_TRUE(graph->dependencies[0].fetched.has_value());
    EXPECT_FALSE(graph->dependencies[0].partOf.has_value());
}

/**
 * An archive is obtained once however many declare it, with or without its
 * hash.
 */
TEST(DependencyGraphTest, ObtainsAnArchiveOnce)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA() + "m = { path = \"../m\" }\n");
    writeLibrary(workspace, "m", "m", "[dependencies]\n" + fetchedA(", sha256 = \"" + HashOfA + "\""));
    writeLibrary(workspace, "store/a", "a");
    FakeArchives archives = archivesOfA(workspace);

    const auto graph = graphOf(workspace, "app", archives.obtainer());

    ASSERT_TRUE(graph.has_value());
    EXPECT_EQ(namesOf(*graph), (std::vector<std::string>{ "a", "m" }));
    EXPECT_EQ(archives.obtained, 1);
}

/**
 * A fetched name declared again from another URL, with another hash or at a
 * path names two projects.
 */
TEST(DependencyGraphTest, ReportsAFetchedNameAskedForElsewhere)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "store/a", "a");
    writeLibrary(workspace, "a", "a");
    const auto conflictOf = [&](const std::string& again) {
        writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA() + "m = { path = \"../m\" }\n");
        writeLibrary(workspace, "m", "m", "[dependencies]\n" + again);
        FakeArchives archives = archivesOfA(workspace);
        const auto graph = graphOf(workspace, "app", archives.obtainer());
        const auto* conflict = graph.has_value() ? nullptr : std::get_if<DependencyConflict>(&graph.error());
        EXPECT_NE(conflict, nullptr) << again;
        EXPECT_EQ(archives.obtained, 1) << again;
        return (conflict != nullptr) ? conflict->second : DependencyRequest{};
    };

    EXPECT_EQ(urlOf(conflictOf("a = { url = \"https://example.org/other.tar.gz\" }\n")), "https://example.org/other.tar.gz");
    EXPECT_EQ(urlOf(conflictOf(fetchedA(", sha256 = \"" + std::string(64, 'b') + "\""))), UrlOfA);
    EXPECT_EQ(conflictOf("a = { path = \"../a\" }\n").path, std::filesystem::path{ "../a" });
}

/**
 * An archive that cannot be obtained is reported with why, before anything is
 * unpacked for it.
 */
TEST(DependencyGraphTest, ReportsAnArchiveThatCannotBeObtained)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA());
    FakeArchives archives;

    const auto graph = graphOf(workspace, "app", archives.obtainer());

    ASSERT_FALSE(graph.has_value());
    const auto* failure = std::get_if<DependencyNotFetched>(&graph.error());
    ASSERT_NE(failure, nullptr);
    EXPECT_EQ(urlOf(failure->request), UrlOfA);
    EXPECT_TRUE(failure->request.path.empty());
    EXPECT_EQ(failure->failure.reason, "not found");
    EXPECT_EQ(failure->failure.hint, "hint: check the url\n");
}

/**
 * A report on what a fetched dependency holds names its URL and where it is
 * unpacked.
 */
TEST(DependencyGraphTest, ReportsWhatAFetchedDependencyHoldsWithWhereItIsUnpacked)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + fetchedA());
    writeLibrary(workspace, "store/a", "other");
    FakeArchives archives = archivesOfA(workspace);

    const auto graph = graphOf(workspace, "app", archives.obtainer());

    ASSERT_FALSE(graph.has_value());
    const auto* named = std::get_if<DependencyNamedOtherwise>(&graph.error());
    ASSERT_NE(named, nullptr);
    EXPECT_EQ(urlOf(named->request), UrlOfA);
    EXPECT_EQ(named->request.path, workspace.path() / "store/a");
}

/**
 * A git dependency is read where the files of its commit are kept, carries
 * the commit and what named it, and holds the paths it declares.
 */
TEST(DependencyGraphTest, ReadsAGitDependencyWhereItsCommitIsKept)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + gitA(", tag = \"v1\"") + "m = { path = \"../m\" }\n");
    writeLibrary(workspace, "m", "m", "[dependencies]\n" + gitA(", tag = \"v1\""));
    writeLibrary(workspace, "store/a", "a", "[dependencies]\nb = { path = \"vendor/b\" }\n");
    writeLibrary(workspace, "store/a/vendor/b", "b");
    int obtained = 0;

    const auto graph = graphOf(workspace, "app", commitsOfA(workspace, obtained));

    ASSERT_TRUE(graph.has_value());
    ASSERT_EQ(namesOf(*graph), (std::vector<std::string>{ "b", "a", "m" }));
    EXPECT_EQ(obtained, 1);
    EXPECT_EQ(graph->dependencies[0].partOf, "a");
    const ResolvedDependency& a = graph->dependencies[1];
    EXPECT_EQ(a.root, workspace.path() / "store/a");
    ASSERT_TRUE(a.fetched.has_value());
    const auto* commit = std::get_if<FetchedCommit>(&*a.fetched);
    ASSERT_NE(commit, nullptr);
    EXPECT_EQ(commit->commit, CommitOfA);
    EXPECT_EQ(commit->source, (GitSource{ .repository = std::string{ RepositoryOfA }, .point = GitPointKind::Tag, .pointName = "v1" }));
}

/**
 * A name asked for at another point of its repository, from another one, or
 * as another kind of source names two projects, without fetching the second.
 */
TEST(DependencyGraphTest, ReportsAGitDependencyAskedForAtAnotherPoint)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "store/a", "a");
    writeLibrary(workspace, "app", "app", "[dependencies]\n" + gitA(", tag = \"v1\"") + "m = { path = \"../m\" }\n");
    const auto secondOf = [&](const std::string& again) {
        writeLibrary(workspace, "m", "m", "[dependencies]\n" + again);
        int obtained = 0;
        const auto graph = graphOf(workspace, "app", commitsOfA(workspace, obtained));
        const auto* conflict = graph.has_value() ? nullptr : std::get_if<DependencyConflict>(&graph.error());
        EXPECT_NE(conflict, nullptr) << again;
        EXPECT_EQ(obtained, 1) << again;
        return (conflict != nullptr) ? conflict->second.requiredBy : std::string{};
    };

    EXPECT_EQ(secondOf(gitA(", tag = \"v2\"")), "m");
    EXPECT_EQ(secondOf(gitA(", branch = \"v1\"")), "m");
    EXPECT_EQ(secondOf(gitA(", rev = \"" + CommitOfA + "\"")), "m");
    EXPECT_EQ(secondOf(gitA("")), "m");
    EXPECT_EQ(secondOf("a = { git = \"https://example.org/other.git\", tag = \"v1\" }\n"), "m");
    EXPECT_EQ(secondOf(fetchedA()), "m");
    EXPECT_EQ(secondOf("a = { path = \"../store/a\" }\n"), "m");
}

/**
 * A commit that cannot be obtained is reported with why.
 */
TEST(DependencyGraphTest, ReportsACommitThatCannotBeObtained)
{
    const TempDirectory workspace;
    writeLibrary(workspace, "app", "app", "[dependencies]\na = { git = \"https://example.org/gone.git\" }\n");
    int obtained = 0;

    const auto graph = graphOf(workspace, "app", commitsOfA(workspace, obtained));

    ASSERT_FALSE(graph.has_value());
    const auto* failure = std::get_if<DependencyNotFetched>(&graph.error());
    ASSERT_NE(failure, nullptr);
    EXPECT_EQ(failure->failure.reason, "not found");
    EXPECT_TRUE(failure->request.remote.has_value());
}
