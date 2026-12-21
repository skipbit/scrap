#include "project/DependencyUse.h"

#include "project/DependencyGraph.h"
#include "project/LanguageStandard.h"
#include "project/Lockfile.h"
#include "project/Manifest.h"
#include "project/SourceCollector.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace scrap::Project;

namespace {

/**
 * A path dependency on @p name, whose public settings reach what uses the
 * project that declares it when @p forwards is true.
 */
Dependency dependencyOn(const std::string& name, const bool forwards = false)
{
    Dependency dependency;
    dependency.name = name;
    dependency.source = PathSource{ .path = "../" + name };
    dependency.forwardsPublicSettings = forwards;
    return dependency;
}

/**
 * The dependency @p name of a graph, whose library is lib<name> and which
 * declares @p dependencies.
 */
ResolvedDependency resolved(const std::string& name, std::vector<Dependency> dependencies = {})
{
    ResolvedDependency dependency;
    dependency.name = name;
    dependency.root = "../" + name;
    Target library;
    library.kind = TargetKind::Library;
    library.name = "lib" + name;
    dependency.targets = { library };
    dependency.library = library;
    dependency.dependencies = std::move(dependencies);
    return dependency;
}

/**
 * The library of the dependency @p name, as resolved() names it.
 */
LibraryName libraryNamed(const std::string& name)
{
    return LibraryName{ .dependency = name, .target = "lib" + name };
}

/**
 * A target of @p kind named @p name, with nothing used or linked yet.
 */
TargetSources targetOf(const std::string& name, const TargetKind kind)
{
    TargetSources entry;
    entry.target.name = name;
    entry.target.kind = kind;
    return entry;
}

}  // namespace

/**
 * A dependency is used through the library its project builds, which may
 * have a name of its own.
 */
TEST(DependencyUseTest, NamesADependencyByItsLibrary)
{
    EXPECT_EQ(libraryOf(resolved("fmt")), (LibraryName{ .dependency = "fmt", .target = "libfmt" }));
}

/**
 * A dependency reaches the project that declares it, and passes on only the
 * dependencies it declares with public = true, through as many projects as
 * pass them on.
 */
TEST(DependencyUseTest, ReachesThroughPublicDependenciesOnly)
{
    const DependencyGraph graph{ .dependencies = { resolved("c"),
                                                   resolved("d"),
                                                   resolved("b", { dependencyOn("c", true), dependencyOn("d") }),
                                                   resolved("a", { dependencyOn("b", true) }) } };

    EXPECT_EQ(librariesReaching({ dependencyOn("a") }, graph), (std::vector<LibraryName>{ libraryNamed("a"), libraryNamed("b"), libraryNamed("c") }));
    EXPECT_EQ(librariesReaching({ dependencyOn("b") }, graph), (std::vector<LibraryName>{ libraryNamed("b"), libraryNamed("c") }));
}

/**
 * A library reached along two ways is listed once, where it is first
 * reached.
 */
TEST(DependencyUseTest, ListsALibraryReachedTwiceOnce)
{
    const DependencyGraph graph{ .dependencies = { resolved("b"), resolved("a", { dependencyOn("b", true) }) } };

    EXPECT_EQ(librariesReaching({ dependencyOn("a"), dependencyOn("b") }, graph), (std::vector<LibraryName>{ libraryNamed("a"), libraryNamed("b") }));
}

/**
 * An executable links every library of the graph, each before those it
 * uses.
 */
TEST(DependencyUseTest, LinksEveryLibraryBeforeThoseItUses)
{
    const DependencyGraph graph{ .dependencies = { resolved("c"), resolved("b", { dependencyOn("c") }), resolved("a", { dependencyOn("b") }) } };

    EXPECT_EQ(librariesLinked(graph), (std::vector<LibraryName>{ libraryNamed("a"), libraryNamed("b"), libraryNamed("c") }));
}

/**
 * Every target uses the libraries reaching the project, after what it used,
 * and only executables link the libraries of the graph.
 */
TEST(DependencyUseTest, AppendsLibrariesToTheTargetsOfTheProject)
{
    const DependencyGraph graph{ .dependencies = { resolved("b"), resolved("a", { dependencyOn("b", true) }) } };
    TargetSources library = targetOf("app", TargetKind::Library);
    library.uses = { libraryNamed("own") };
    const TargetSources executable = targetOf("tool", TargetKind::Executable);

    const auto targets = withLibrariesOfDependencies({ library, executable }, { dependencyOn("a") }, graph);

    ASSERT_EQ(targets.size(), 2U);
    EXPECT_EQ(targets[0].uses, (std::vector<LibraryName>{ libraryNamed("own"), libraryNamed("a"), libraryNamed("b") }));
    EXPECT_TRUE(targets[0].links.empty());
    EXPECT_EQ(targets[1].uses, (std::vector<LibraryName>{ libraryNamed("a"), libraryNamed("b") }));
    EXPECT_EQ(targets[1].links, (std::vector<LibraryName>{ libraryNamed("a"), libraryNamed("b") }));
}

/**
 * The library of a dependency is placed where the dependency is, and uses
 * the libraries its own dependencies reach.
 */
TEST(DependencyUseTest, FinishesTheLibraryTargetOfADependency)
{
    ResolvedDependency dependency = resolved("a", { dependencyOn("b", true) });
    dependency.standard = LanguageStandard::Cxx20;
    dependency.cStandard = CStandard::C11;
    dependency.takesStandardsOfDeclarer = true;
    const DependencyGraph graph{ .dependencies = { resolved("b"), dependency } };
    TargetSources collected = targetOf("liba", TargetKind::Library);
    collected.sources = { "src/a.cpp" };

    const TargetSources entry = finishLibraryTarget(dependency, graph, std::move(collected));

    EXPECT_EQ(entry.target.name, "liba");
    EXPECT_EQ(entry.sources, (std::vector<std::filesystem::path>{ "src/a.cpp" }));
    EXPECT_EQ(entry.uses, (std::vector<LibraryName>{ libraryNamed("b") }));
    ASSERT_TRUE(entry.dependency.has_value());
    EXPECT_EQ(entry.dependency->name, "a");
    EXPECT_EQ(entry.dependency->root, std::filesystem::path{ "../a" });
    EXPECT_EQ(entry.dependency->standard, LanguageStandard::Cxx20);
    EXPECT_EQ(entry.dependency->cStandard, CStandard::C11);
    EXPECT_TRUE(entry.dependency->takesStandardsOfDeclarer);
}

/**
 * The library of a dependency built from its definition has the sources it
 * lists, each once, normalized and sorted.
 */
TEST(DependencyUseTest, ListsTheSourcesOfADefinitionOnceInOrder)
{
    const ResolvedDependency dependency = resolved("a");
    const std::vector<std::filesystem::path> listed{ "src/b.cc", "./src/a.cc", "src/x/../b.cc" };

    const TargetSources entry = definedLibraryTarget(dependency.library, listed);

    EXPECT_EQ(entry.target.name, "liba");
    EXPECT_EQ(entry.sources, (std::vector<std::filesystem::path>{ "src/a.cc", "src/b.cc" }));
}

/**
 * The lockfile fixes each dependency by the directory it is in, in the order
 * of their names.
 */
TEST(DependencyUseTest, LocksEachDependencyByItsPathInTheOrderOfItsName)
{
    const DependencyGraph graph{ .dependencies = { resolved("b"), resolved("a") } };

    const Lockfile lockfile = lockfileOf(graph, std::nullopt);

    EXPECT_EQ(lockfile,
              (Lockfile{ .dependencies = { LockedDependency{ .name = "a", .source = LockedPath{ .path = "../a" } },
                                           LockedDependency{ .name = "b", .source = LockedPath{ .path = "../b" } } } }));
}

/**
 * The library a dependency is finished as is known by the name that uses of
 * the dependency give it.
 */
TEST(DependencyUseTest, NamesTheFinishedLibraryAsTheDependencyDoes)
{
    const ResolvedDependency dependency = resolved("a");
    const DependencyGraph graph{ .dependencies = { dependency } };

    const TargetSources entry = finishLibraryTarget(dependency, graph, targetOf("liba", TargetKind::Library));

    EXPECT_EQ(libraryNameOf(entry), libraryOf(dependency));
}

/**
 * The files of a fetched dependency, and of one at a path inside it, are
 * among those of the fetched one; a directory of this machine is in none.
 */
TEST(DependencyUseTest, FindsTheFetchedRootADependencyLiesIn)
{
    ResolvedDependency fetched = resolved("a");
    fetched.root = "/store/a";
    fetched.fetched = FetchedArchive{ .url = "https://example.com/a.tar.gz", .sha256 = std::string(64, '0') };
    ResolvedDependency inside = resolved("b");
    inside.root = "/store/a/vendor/b";
    inside.partOf = "a";
    const ResolvedDependency local = resolved("c");
    const DependencyGraph graph{ .dependencies = { inside, fetched, local } };

    EXPECT_EQ(fetchedRootOf(fetched, graph), std::filesystem::path{ "/store/a" });
    EXPECT_EQ(fetchedRootOf(inside, graph), std::filesystem::path{ "/store/a" });
    EXPECT_FALSE(fetchedRootOf(local, graph).has_value());
}

/**
 * The finished library tells whether its files are fetched, as those at a
 * path inside a fetched dependency are.
 */
TEST(DependencyUseTest, TellsWhetherTheFinishedLibraryIsFetched)
{
    ResolvedDependency fetched = resolved("a");
    fetched.fetched = FetchedArchive{ .url = "https://example.com/a.tar.gz", .sha256 = std::string(64, '0') };
    ResolvedDependency inside = resolved("b");
    inside.partOf = "a";
    const ResolvedDependency local = resolved("c");
    const DependencyGraph graph{ .dependencies = { inside, fetched, local } };
    const auto isFetched = [&graph](const ResolvedDependency& dependency) {
        return finishLibraryTarget(dependency, graph, targetOf("lib", TargetKind::Library)).dependency->isFetched;
    };

    EXPECT_TRUE(isFetched(fetched));
    EXPECT_TRUE(isFetched(inside));
    EXPECT_FALSE(isFetched(local));
}
