#include "project/SourceCollector.h"

#include "project/Manifest.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

using namespace scrap::Project;
using scrap::TestSupport::TempDirectory;

namespace {

constexpr const char* SourceText = "int value() { return 0; }\n";

Target executableNamed(const char* name, const char* entryPoint)
{
    return Target{ .kind = TargetKind::Executable, .name = name, .source = entryPoint };
}

Target libraryNamed(const char* name, const char* entryPoint)
{
    return Target{ .kind = TargetKind::Library, .name = name, .source = entryPoint };
}

/**
 * Whether the file system holding @p directory reaches a file under a
 * spelling that differs from its name only in case.
 */
bool ignoresCase(const TempDirectory& directory)
{
    directory.writeFile("Probe", "");
    std::error_code ec;
    return std::filesystem::exists(directory.path() / "probe", ec);
}

}  // namespace

/**
 * Sources anywhere below src/ are compiled, sorted so the list does not depend
 * on the order the file system reports.
 */
TEST(SourceCollectorTest, CollectsEverySourceBelowSrc)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/util.cpp", SourceText);
    temp.writeFile("src/detail/helper.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/detail/helper.cpp", "src/main.cpp", "src/util.cpp" }));
}

/**
 * A source is recognised by its extension, and nothing else below src/ is.
 */
TEST(SourceCollectorTest, RecognisesTheAcceptedExtensions)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/legacy.cc", SourceText);
    temp.writeFile("src/other.cxx", SourceText);
    temp.writeFile("src/interface.h", "#pragma once\n");
    temp.writeFile("src/notes.txt", "not a source\n");

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/legacy.cc", "src/main.cpp", "src/other.cxx" }));
}

/**
 * A source extension spelled in another case is left out, as before, so a
 * project builds what it built.
 */
TEST(SourceCollectorTest, LeavesOutASourceExtensionSpelledInAnotherCase)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/Helper.Cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp" }));
    EXPECT_EQ(collected->leftOut, (std::vector<LeftOutEntry>{ { .path = "src/Helper.Cpp", .reason = LeftOutReason::ExtensionSpelling } }));
}

/**
 * A .c file is a source, and is told apart from the C++ ones by its
 * extension alone.
 */
TEST(SourceCollectorTest, RecognisesACSource)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/helper.c", "int helper(void) { return 0; }\n");

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/helper.c", "src/main.cpp" }));
    EXPECT_EQ(languageOf("src/helper.c"), SourceLanguage::C);
    EXPECT_EQ(languageOf("src/main.cpp"), SourceLanguage::Cxx);
    EXPECT_EQ(languageOf("src/Main.CPP"), SourceLanguage::Cxx);
    EXPECT_EQ(languageOf("src/main.C"), SourceLanguage::Cxx);
}

/**
 * An upper-case .C is the C extension spelled in another case, and is left
 * out as the C++ ones spelled so are.
 */
TEST(SourceCollectorTest, LeavesOutAnUpperCaseC)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/legacy.C", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp" }));
    EXPECT_EQ(collected->leftOut, (std::vector<LeftOutEntry>{ { .path = "src/legacy.C", .reason = LeftOutReason::ExtensionSpelling } }));
}

/**
 * A declared entry point is built whatever the case of its extension.
 */
TEST(SourceCollectorTest, BuildsADeclaredEntryPointSpelledInAnotherCase)
{
    const TempDirectory temp;
    temp.writeFile("src/Main.CPP", SourceText);
    temp.writeFile("src/util.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/Main.CPP") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/Main.CPP", "src/util.cpp" }));
    EXPECT_TRUE(collected->leftOut.empty());
}

/**
 * Two executables share the code beside them and differ in the file that
 * starts each one.
 */
TEST(SourceCollectorTest, ExcludesTheEntryPointOfAnotherTarget)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/tool.cpp", SourceText);
    temp.writeFile("src/shared.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp"), executableNamed("tool", "src/tool.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 2);
    EXPECT_EQ(collected->targets[0].target.name, "app");
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp", "src/shared.cpp" }));
    EXPECT_EQ(collected->targets[1].target.name, "tool");
    EXPECT_EQ(collected->targets[1].sources, (std::vector<std::filesystem::path>{ "src/shared.cpp", "src/tool.cpp" }));
}

/**
 * An entry point written with a "." component names the file the scan found,
 * so it is compiled once rather than added a second time.
 */
TEST(SourceCollectorTest, MatchesAnEntryPointWrittenWithADotComponent)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/util.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "./src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp", "src/util.cpp" }));
}

/**
 * The same spelling is recognised when another target declared it, so one
 * executable's entry point stays out of the other's sources.
 */
TEST(SourceCollectorTest, ExcludesAnEntryPointWrittenWithADotComponent)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/tool.cpp", SourceText);

    const auto collected
        = collectSources(temp.path(), { executableNamed("app", "./src/main.cpp"), executableNamed("tool", "src/tool.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 2);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp" }));
    EXPECT_EQ(collected->targets[1].sources, (std::vector<std::filesystem::path>{ "src/tool.cpp" }));
}

/**
 * On a file system that ignores case, an entry point spelled with another case
 * reaches the file the scan found, which would be compiled under both
 * spellings, so the declaration is reported.
 */
TEST(SourceCollectorTest, ReportsAnEntryPointSpelledWithAnotherCase)
{
    const TempDirectory temp;
    if (! ignoresCase(temp)) {
        GTEST_SKIP() << "case-sensitive file system";
    }
    temp.writeFile("src/main.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/Main.cpp") });

    ASSERT_FALSE(collected.has_value());
    const auto* const named = std::get_if<SourceNamedTwice>(&collected.error());
    ASSERT_NE(named, nullptr);
    EXPECT_EQ(named->declared, "src/Main.cpp");
    EXPECT_EQ(named->found, "src/main.cpp");
}

/**
 * A declared file that is a hard link to a source below src/ is the same file
 * under another path, which would be compiled under both, so the declaration
 * is reported.
 */
TEST(SourceCollectorTest, ReportsAnEntryPointLinkedToASource)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.makeDirectory("extra");
    std::error_code ec;
    std::filesystem::create_hard_link(temp.path() / "src/main.cpp", temp.path() / "extra/main.cpp", ec);
    if (ec) {
        GTEST_SKIP() << "no hard link: " << ec.message();
    }

    const auto collected = collectSources(temp.path(), { executableNamed("app", "extra/main.cpp") });

    ASSERT_FALSE(collected.has_value());
    const auto* const named = std::get_if<SourceNamedTwice>(&collected.error());
    ASSERT_NE(named, nullptr);
    EXPECT_EQ(named->declared, "extra/main.cpp");
    EXPECT_EQ(named->found, "src/main.cpp");
}

/**
 * On a file system that tells case apart, two names differing only in case
 * are two files, and the declared one is the entry point.
 */
TEST(SourceCollectorTest, KeepsTwoFilesWhoseNamesDifferOnlyInCase)
{
    const TempDirectory temp;
    if (ignoresCase(temp)) {
        GTEST_SKIP() << "case-insensitive file system";
    }
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/Main.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/Main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/Main.cpp", "src/main.cpp" }));
}

/**
 * A declaration states what to build wherever the file sits, so an entry point
 * the scan does not reach is compiled all the same.
 */
TEST(SourceCollectorTest, KeepsAnEntryPointOutsideTheSourceDirectory)
{
    const TempDirectory temp;
    temp.writeFile("src/util.cpp", SourceText);
    temp.writeFile("app/start.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "app/start.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "app/start.cpp", "src/util.cpp" }));
}

/**
 * A declared entry point the scan did not find takes its place in the sorted
 * list. The file is missing, which the compiler reports.
 */
TEST(SourceCollectorTest, PlacesAnEntryPointTheScanDidNotFindInOrder)
{
    const TempDirectory temp;
    temp.writeFile("src/a.cpp", SourceText);
    temp.writeFile("src/c.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/b.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/a.cpp", "src/b.cpp", "src/c.cpp" }));
}

/**
 * A project without src/ still builds the entry point it declared; reporting a
 * source that is not there is the build's to do.
 */
TEST(SourceCollectorTest, ReturnsTheEntryPointWhenThereIsNoSourceDirectory)
{
    const TempDirectory temp;

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp" }));
}

/**
 * A directory that exists and cannot be read is reported. Leaving its sources
 * out would link an artifact from fewer files than the project holds, and
 * nothing later would name what went missing.
 */
TEST(SourceCollectorTest, ReportsASourceDirectoryItCannotRead)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    const std::filesystem::path locked = temp.makeDirectory("src/locked");
    temp.writeFile("src/locked/hidden.cpp", SourceText);

    std::error_code ec;
    std::filesystem::permissions(locked, std::filesystem::perms::none, ec);
    ASSERT_FALSE(ec) << ec.message();

    // A user who reads the directory anyway, root among them, cannot observe
    // the failure; the fixture is restored before skipping so it can be removed.
    const std::filesystem::directory_iterator probe(locked, ec);
    if (! ec) {
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);
        GTEST_SKIP() << "this user reads a directory with no permissions";
    }

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);

    ASSERT_FALSE(collected.has_value());
    EXPECT_EQ(std::get<SourceScanFailure>(collected.error()).directory, locked);
    EXPECT_FALSE(std::get<SourceScanFailure>(collected.error()).reason.empty());
}

/**
 * A directory whose state cannot be determined at all, here through a link
 * that points at itself, is reported rather than read as one that is absent.
 */
TEST(SourceCollectorTest, ReportsASourceDirectoryItCannotExamine)
{
    const TempDirectory temp;
    std::filesystem::create_directory_symlink("src", temp.path() / "src");

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_FALSE(collected.has_value());
    EXPECT_EQ(std::get<SourceScanFailure>(collected.error()).directory, temp.path() / "src");
    EXPECT_FALSE(std::get<SourceScanFailure>(collected.error()).reason.empty());
}

/**
 * A symbolic link below src/ to a directory outside it is not followed, and
 * the scan goes on past it.
 */
TEST(SourceCollectorTest, LeavesOutALinkToADirectoryOutsideSrc)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("shared/util.cpp", SourceText);
    std::error_code ec;
    std::filesystem::create_directory_symlink("../shared", temp.path() / "src" / "shared", ec);
    if (ec) {
        GTEST_SKIP() << "the file system cannot hold a symbolic link: " << ec.message();
    }

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp" }));
    EXPECT_EQ(collected->leftOut, (std::vector<LeftOutEntry>{ { .path = "src/shared", .reason = LeftOutReason::DirectoryLink } }));
}

/**
 * A symbolic link to a directory that the scan walks below src/ leaves
 * nothing out: the sources there are built under their own path.
 */
TEST(SourceCollectorTest, ListsNoLinkToADirectoryTheScanWalks)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/real/util.cpp", SourceText);
    std::error_code ec;
    std::filesystem::create_directory_symlink("real", temp.path() / "src" / "alias", ec);
    if (ec) {
        GTEST_SKIP() << "the file system cannot hold a symbolic link: " << ec.message();
    }
    std::filesystem::create_directory_symlink(".", temp.path() / "src" / "self");

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp", "src/real/util.cpp" }));
    EXPECT_TRUE(collected->leftOut.empty());
}

/**
 * A link below src/ that reaches a directory outside src/ through another
 * link below src/ still leaves that directory out.
 */
TEST(SourceCollectorTest, LeavesOutALinkThatReachesOutsideSrcThroughAnother)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("shared/util.cpp", SourceText);
    std::error_code ec;
    std::filesystem::create_directory_symlink("../shared", temp.path() / "src" / "shared", ec);
    if (ec) {
        GTEST_SKIP() << "the file system cannot hold a symbolic link: " << ec.message();
    }
    std::filesystem::create_directory_symlink("shared", temp.path() / "src" / "again");

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp" }));
    EXPECT_EQ(collected->leftOut, (std::vector<LeftOutEntry>{ { .path = "src/again", .reason = LeftOutReason::DirectoryLink }, { .path = "src/shared", .reason = LeftOutReason::DirectoryLink } }));
}

/**
 * A symbolic link named as a source that names no file is left out.
 */
TEST(SourceCollectorTest, LeavesOutALinkToNothing)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    std::error_code ec;
    std::filesystem::create_symlink("../shared/util.cpp", temp.path() / "src" / "util.cpp", ec);
    if (ec) {
        GTEST_SKIP() << "the file system cannot hold a symbolic link: " << ec.message();
    }

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp" }));
    EXPECT_EQ(collected->leftOut, (std::vector<LeftOutEntry>{ { .path = "src/util.cpp", .reason = LeftOutReason::BrokenLink } }));
}

/**
 * Everything left out is listed, sorted so the list does not depend on the
 * order the file system reports.
 */
TEST(SourceCollectorTest, ListsWhatIsLeftOutInOrder)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/c/Three.CC", SourceText);
    temp.writeFile("src/a/One.Cpp", SourceText);
    temp.writeFile("src/b/Two.CXX", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    EXPECT_EQ(collected->leftOut,
              (std::vector<LeftOutEntry>{ { .path = "src/a/One.Cpp", .reason = LeftOutReason::ExtensionSpelling },
                                          { .path = "src/b/Two.CXX", .reason = LeftOutReason::ExtensionSpelling },
                                          { .path = "src/c/Three.CC", .reason = LeftOutReason::ExtensionSpelling } }));
}

/**
 * A symbolic link to a file below src/ is compiled as the file it names.
 */
TEST(SourceCollectorTest, ReadsALinkToAFileAsTheFileItNames)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("shared/util.cpp", SourceText);
    std::error_code ec;
    std::filesystem::create_symlink("../shared/util.cpp", temp.path() / "src" / "util.cpp", ec);
    if (ec) {
        GTEST_SKIP() << "the file system cannot hold a symbolic link: " << ec.message();
    }

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp", "src/util.cpp" }));
}

/**
 * Beside a library, the sources below src/ belong to the library, except the
 * entry points of the executables, and each executable keeps its entry point
 * alone.
 */
TEST(SourceCollectorTest, GivesTheSourcesBesideALibraryToTheLibrary)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/tool.cpp", SourceText);
    temp.writeFile("src/core.cpp", SourceText);
    temp.writeFile("src/detail.cpp", SourceText);

    const auto collected = collectSources(temp.path(),
                                          { executableNamed("app", "src/main.cpp"), executableNamed("tool", "src/tool.cpp"), libraryNamed("core", "") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 3);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "src/main.cpp" }));
    EXPECT_EQ(collected->targets[1].sources, (std::vector<std::filesystem::path>{ "src/tool.cpp" }));
    EXPECT_EQ(collected->targets[2].sources, (std::vector<std::filesystem::path>{ "src/core.cpp", "src/detail.cpp" }));
}

/**
 * Each executable of a project with a library uses the library and links
 * it; the library uses nothing, and neither does an executable of a project
 * without one.
 */
TEST(SourceCollectorTest, HasEachExecutableUseTheLibrary)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);
    temp.writeFile("src/core.cpp", SourceText);

    const auto withLibrary = collectSources(temp.path(), { executableNamed("app", "src/main.cpp"), libraryNamed("core", "") });
    const auto alone = collectSources(temp.path(), { executableNamed("app", "src/main.cpp") });

    ASSERT_TRUE(withLibrary.has_value());
    ASSERT_EQ(withLibrary->targets.size(), 2);
    const std::vector<LibraryName> core{ LibraryName{ .dependency = {}, .target = "core" } };
    EXPECT_EQ(withLibrary->targets[0].uses, core);
    EXPECT_EQ(withLibrary->targets[0].links, core);
    EXPECT_TRUE(withLibrary->targets[1].uses.empty());
    EXPECT_TRUE(withLibrary->targets[1].links.empty());
    ASSERT_TRUE(alone.has_value());
    ASSERT_EQ(alone->targets.size(), 1);
    EXPECT_TRUE(alone->targets[0].uses.empty());
    EXPECT_TRUE(alone->targets[0].links.empty());
}

/**
 * The file a library names is added to its sources, wherever it sits.
 */
TEST(SourceCollectorTest, AddsTheFileALibraryNames)
{
    const TempDirectory temp;
    temp.writeFile("src/core.cpp", SourceText);
    temp.writeFile("extra/glue.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { libraryNamed("core", "./extra/glue.cpp") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 1);
    EXPECT_EQ(collected->targets[0].sources, (std::vector<std::filesystem::path>{ "extra/glue.cpp", "src/core.cpp" }));
}

/**
 * A library with no src/ and no file named has no sources, which the build
 * reports.
 */
TEST(SourceCollectorTest, GivesALibraryNothingWithoutSources)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);

    const auto collected = collectSources(temp.path(), { executableNamed("app", "src/main.cpp"), libraryNamed("core", "") });

    ASSERT_TRUE(collected.has_value());
    ASSERT_EQ(collected->targets.size(), 2);
    EXPECT_TRUE(collected->targets[1].sources.empty());
}

/**
 * Without a target there is nothing to collect, whatever src/ holds.
 */
TEST(SourceCollectorTest, CollectsNothingWithoutATarget)
{
    const TempDirectory temp;
    temp.writeFile("src/main.cpp", SourceText);

    const auto collected = collectSources(temp.path(), {});

    ASSERT_TRUE(collected.has_value());
    EXPECT_TRUE(collected->targets.empty());
}
