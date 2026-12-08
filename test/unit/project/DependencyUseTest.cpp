#include "project/DependencyUse.h"

#include "project/DependencyGraph.h"
#include "project/Manifest.h"
#include "project/SourceCollector.h"

#include <gtest/gtest.h>

#include <string>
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
    dependency.manifest.package.name = name;
    Target library;
    library.kind = TargetKind::Library;
    library.name = "lib" + name;
    dependency.manifest.targets = { library };
    dependency.library = library;
    dependency.manifest.dependencies = std::move(dependencies);
    return dependency;
}

/**
 * The library of the dependency @p name, as resolved() names it.
 */
LibraryName libraryNamed(const std::string& name)
{
    return LibraryName{ .dependency = name, .target = "lib" + name };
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
