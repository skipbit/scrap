#include "command/DependencyDiagnostic.h"

#include "project/DependencyGraph.h"
#include "project/LanguageStandard.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"
#include "project/SourceCollector.h"

#include <gtest/gtest.h>

#include <cerrno>
#include <optional>
#include <string>
#include <system_error>

using namespace scrap::Project;
using scrap::Command::renderDependencyGraphError;
using scrap::Command::renderLockfileError;
using scrap::Command::renderLockfileOutdated;
using scrap::Command::renderLockfileWriteFailure;
using scrap::Command::renderUnsupportedStandard;

namespace {

/**
 * The request of the project app for mylib at ../mylib.
 */
DependencyRequest mylibOfApp()
{
    return DependencyRequest{ .name = "mylib", .requiredBy = "app", .path = "../mylib", .remote = std::nullopt };
}

}  // namespace

/**
 * A dependency that names another project says which project it is, and
 * how to make the two agree.
 */
TEST(DependencyDiagnosticTest, RendersADependencyNamedOtherwise)
{
    EXPECT_EQ(renderDependencyGraphError(DependencyNamedOtherwise{ .request = mylibOfApp(), .packageName = "mylib2" }),
              "error: the dependency 'mylib' of 'app' at '../mylib' is the project 'mylib2'\n"
              "hint: name the dependency 'mylib2', or point path at the project 'mylib'\n");
}

/**
 * A fetched dependency is named by its URL, and a report on what it holds
 * says where it is kept.
 */
TEST(DependencyDiagnosticTest, RendersAFetchedDependencyByItsUrl)
{
    const DependencyRequest request{ .name = "mylib", .requiredBy = "app", .path = "/home/u/.scrap/sources/url/x", .remote = UrlSource{ .url = "https://example.org/mylib.tar.gz", .sha256 = std::nullopt } };

    EXPECT_EQ(renderDependencyGraphError(DependencyNamedOtherwise{ .request = request, .packageName = "mylib2" }),
              "error: the dependency 'mylib' of 'app' from 'https://example.org/mylib.tar.gz' is the project 'mylib2'\n"
              "note: it is kept at '/home/u/.scrap/sources/url/x'\n"
              "hint: name the dependency 'mylib2', or point url at the project 'mylib'\n");
}

/**
 * A git dependency is named by its repository and what it names there.
 */
TEST(DependencyDiagnosticTest, RendersAGitDependencyByWhatItNames)
{
    const auto request = [](const std::string& requiredBy, const GitPointKind point, const std::string& name) {
        return DependencyRequest{ .name = "z", .requiredBy = requiredBy, .path = {}, .remote = GitSource{ .repository = "https://example.org/z.git", .point = point, .pointName = name } };
    };

    EXPECT_EQ(renderDependencyGraphError(DependencyConflict{ .first = request("x", GitPointKind::Tag, "v1"), .second = request("y", GitPointKind::DefaultBranch, "") }),
              "error: the name 'z' names two projects: the dependency 'z' of 'x' from 'https://example.org/z.git' at tag 'v1', and the dependency 'z' of 'y' from 'https://example.org/z.git'\n"
              "hint: point every dependency of that name at one project\n");
    DependencyRequest kept = request("x", GitPointKind::Branch, "main");
    kept.path = "/home/u/.scrap/sources/git/c";
    EXPECT_EQ(renderDependencyGraphError(DependencyWithoutBuild{ .request = kept }),
              "error: nothing says how to build the dependency 'z' of 'x' from 'https://example.org/z.git' at branch 'main': it has no scrap.toml or CMakeLists.txt\n"
              "note: it is kept at '/home/u/.scrap/sources/git/c'\n"
              "hint: define how to build it in [dependencies.z.lib], or point git at a scrap project\n");
}

/**
 * A dependency that cannot be fetched says why, and what the one that
 * fetches it says to do next.
 */
TEST(DependencyDiagnosticTest, RendersADependencyNotFetched)
{
    const DependencyRequest request{ .name = "mylib", .requiredBy = "app", .path = {}, .remote = UrlSource{ .url = "https://example.org/mylib.tar.gz", .sha256 = std::nullopt } };

    EXPECT_EQ(renderDependencyGraphError(DependencyNotFetched{ .request = request, .failure = { .step = ObtainStep::Fetch, .reason = "timed out", .note = {}, .hint = "hint: try again\n" } }),
              "error: cannot fetch the dependency 'mylib' of 'app' from 'https://example.org/mylib.tar.gz': timed out\n"
              "hint: try again\n");
}

/**
 * A dependency this machine cannot keep is told apart from one that cannot be
 * fetched.
 */
TEST(DependencyDiagnosticTest, RendersADependencyNotStored)
{
    const DependencyRequest request{ .name = "mylib", .requiredBy = "app", .path = {}, .remote = UrlSource{ .url = "https://example.org/mylib.tar.gz", .sha256 = std::nullopt } };

    EXPECT_EQ(renderDependencyGraphError(DependencyNotFetched{ .request = request, .failure = { .step = ObtainStep::Store, .reason = "cannot write '/x'", .note = {}, .hint = "hint: free it\n" } }),
              "error: cannot store the dependency 'mylib' of 'app' from 'https://example.org/mylib.tar.gz': cannot write '/x'\n"
              "hint: free it\n");
}

/**
 * A path outside a fetched dependency names the declaration, the fetched
 * dependency and where it is kept.
 */
TEST(DependencyDiagnosticTest, RendersAPathOutsideAFetchedDependency)
{
    const DependencyRequest request{ .name = "core", .requiredBy = "a", .path = "/home/u/.scrap/sources/url/other", .remote = std::nullopt };

    EXPECT_EQ(renderDependencyGraphError(DependencyOutsideFetched{ .request = request, .fetched = "a", .fetchedRoot = "/home/u/.scrap/sources/url/x" }),
              "error: the dependency 'core' of 'a' at '/home/u/.scrap/sources/url/other' is outside the fetched dependency 'a'\n"
              "note: 'a' is kept at '/home/u/.scrap/sources/url/x'\n"
              "hint: use a version of 'a' that holds every path dependency it declares\n");
}

/**
 * A dependency with nothing that says how to build it points at a
 * definition.
 */
TEST(DependencyDiagnosticTest, RendersADependencyWithoutABuild)
{
    EXPECT_EQ(renderDependencyGraphError(DependencyWithoutBuild{ .request = mylibOfApp() }),
              "error: nothing says how to build the dependency 'mylib' of 'app' at '../mylib': it has no scrap.toml or CMakeLists.txt\n"
              "hint: define how to build it in [dependencies.mylib.lib], or point path at a scrap project\n");
}

/**
 * libs or cmake-args on a scrap project say they are not used, and both ways
 * out of it.
 */
TEST(DependencyDiagnosticTest, RendersCmakeKeysThatAreNotUsed)
{
    EXPECT_EQ(renderDependencyGraphError(DependencyCmakeKeysUnused{ .request = mylibOfApp() }),
              "error: the dependency 'mylib' of 'app' at '../mylib' is a scrap project, which uses no libs or cmake-args\n"
              "hint: remove them from [dependencies], or add build = \"cmake\" to have CMake build the dependency\n");
}

/**
 * A conflict with the project itself names the project rather than a
 * dependency of nothing.
 */
TEST(DependencyDiagnosticTest, RendersAConflictWithTheProjectItself)
{
    const DependencyRequest project{ .name = "app", .requiredBy = {}, .path = ".", .remote = std::nullopt };
    const DependencyRequest other{ .name = "app", .requiredBy = "mylib", .path = "../app", .remote = std::nullopt };

    EXPECT_EQ(renderDependencyGraphError(DependencyConflict{ .first = project, .second = other }),
              "error: the name 'app' names two projects: the project 'app' itself, and the dependency 'app' of 'mylib' at '../app'\n"
              "hint: point every dependency of that name at one project\n");
}

/**
 * A dependency declared two ways names both declarations and how to make
 * them agree.
 */
TEST(DependencyDiagnosticTest, RendersADependencyBuiltTwoWays)
{
    const DependencyRequest first{ .name = "x", .requiredBy = "app", .path = "../x", .remote = std::nullopt };
    const DependencyRequest second{ .name = "x", .requiredBy = "mid", .path = "../x", .remote = std::nullopt };

    EXPECT_EQ(renderDependencyGraphError(DependencyBuiltTwoWays{ .first = first, .second = second }),
              "error: two declarations build the dependency 'x' differently: the dependency 'x' of 'app' at '../x', and the dependency 'x' of 'mid' at '../x'\n"
              "hint: give each the same build, libs, cmake-args and [dependencies.x.lib], the last from projects of the same std and c-std, or declare it in one project alone\n");
}

/**
 * A cycle is shown from its first project back to it.
 */
TEST(DependencyDiagnosticTest, RendersACycle)
{
    EXPECT_EQ(renderDependencyGraphError(DependencyCycle{ .names = { "a", "b", "a" } }),
              "error: the dependencies form a cycle: a -> b -> a\n"
              "hint: remove one of the dependencies of the cycle\n");
}

/**
 * A dependency to be built with CMake that has no CMakeLists.txt names where
 * it was looked for and both ways out of it.
 */
TEST(DependencyDiagnosticTest, RendersADependencyWithoutCmakeLists)
{
    EXPECT_EQ(renderDependencyGraphError(DependencyWithoutCmakeLists{ .request = mylibOfApp() }),
              "error: the dependency 'mylib' of 'app' at '../mylib' is to be built with CMake, and has no CMakeLists.txt\n"
              "hint: remove build = \"cmake\", or point path at a directory with a CMakeLists.txt\n");
}

/**
 * The manifest of a dependency that cannot be read is shown as a manifest
 * is, with the dependency it belongs to.
 */
TEST(DependencyDiagnosticTest, RendersTheManifestOfADependency)
{
    const ManifestError invalid{ .file = "../mylib/scrap.toml", .position = std::nullopt, .key = "package.name", .message = "required key is missing", .kind = ManifestErrorKind::Invalid };

    EXPECT_EQ(renderDependencyGraphError(DependencyManifestInvalid{ .request = mylibOfApp(), .error = invalid }),
              describe(invalid) + "\nnote: scrap.toml of the dependency 'mylib' of 'app' at '../mylib'\n"
                                  "hint: correct the scrap.toml of the dependency and run the command again\n");
}

/**
 * A lockfile that cannot be read as one points at correcting it, or at
 * having it written again.
 */
TEST(DependencyDiagnosticTest, RendersALockfileThatCannotBeRead)
{
    const ManifestError invalid{ .file = "scrap.lock", .position = std::nullopt, .key = "version", .message = "is format 2, which this version of scrap does not read; update scrap", .kind = ManifestErrorKind::Invalid };

    EXPECT_EQ(renderLockfileError(invalid), describe(invalid) + "\nhint: correct scrap.lock, or remove it to have the build write it again\n");
}

/**
 * A project directory that cannot be resolved is named with the reason the
 * system gave.
 */
TEST(DependencyDiagnosticTest, RendersAProjectThatCannotBeResolved)
{
    const ProjectUnresolved error{ .root = "/home/me/app", .reason = "Permission denied" };

    EXPECT_EQ(renderDependencyGraphError(error),
              "error: cannot resolve the project directory '/home/me/app': Permission denied\n"
              "hint: check that the project directory and those above it can be read\n");
}

/**
 * A lockfile that cannot be written names the reason the system gave.
 */
TEST(DependencyDiagnosticTest, RendersALockfileThatCannotBeWritten)
{
    const std::error_code code{ EROFS, std::generic_category() };

    EXPECT_EQ(renderLockfileWriteFailure(code), "error: cannot write scrap.lock: " + code.message() + "\nhint: check that the project directory can be written\n");
}

/**
 * A standard the project of a dependency states that the compiler cannot
 * build names the dependency, and points at its manifest to lower it.
 */
TEST(DependencyDiagnosticTest, RendersAStandardOfADependencyTheCompilerCannotBuild)
{
    const DependencyPlacement mylib{ .name = "mylib", .root = "../mylib", .standard = LanguageStandard::Cxx26, .cStandard = CStandard::C23 };

    EXPECT_EQ(renderUnsupportedStandard("/usr/bin/g++", LanguageStandard::Cxx26, mylib),
              "error: '/usr/bin/g++' does not support C++26, which the dependency 'mylib' states\n"
              "hint: use a newer compiler, or set std in ../mylib/scrap.toml to an older standard\n");
}

/**
 * A C standard of a dependency the C compiler cannot build points at c-std,
 * not std.
 */
TEST(DependencyDiagnosticTest, RendersACStandardOfADependencyTheCCompilerCannotBuild)
{
    const DependencyPlacement mylib{ .name = "mylib", .root = "../mylib", .standard = LanguageStandard::Cxx26, .cStandard = CStandard::C23 };

    EXPECT_EQ(renderUnsupportedStandard("/usr/bin/gcc", CStandard::C23, mylib),
              "error: '/usr/bin/gcc' does not support C23, which the dependency 'mylib' states\n"
              "hint: use a newer compiler, or set c-std in ../mylib/scrap.toml to an older standard\n");
}

/**
 * A lockfile that has to be updated is reported with each dependency it lacks
 * or holds otherwise, and each the project no longer has.
 */
TEST(DependencyDiagnosticTest, RendersALockfileThatHasToBeUpdated)
{
    const auto at = [](const std::string& name, const std::string& path) {
        return LockedDependency{ .name = name, .source = LockedPath{ .path = path } };
    };
    const Lockfile before{ .dependencies = { at("gone", "../gone"), at("moved", "../a"), at("same", "../same") } };
    const Lockfile after{ .dependencies = { at("added", "../added"), at("moved", "../b"), at("same", "../same") } };

    EXPECT_EQ(renderLockfileOutdated(before, after),
              "error: scrap.lock has to be updated, and --locked forbids it\n"
              "note: it does not hold 'added' as the project has it\n"
              "note: it does not hold 'moved' as the project has it\n"
              "note: it holds 'gone', which the project no longer has\n"
              "hint: run the command once without --locked to update scrap.lock\n");
}
