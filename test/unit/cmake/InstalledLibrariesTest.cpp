#include "cmake/InstalledLibraries.h"

#include "cmake/CmakeBuild.h"
#include "support/TempDirectory.h"
#include "unit/cmake/CmakeProject.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

using namespace scrap::Cmake;
using namespace scrap::CmakeTest;
using scrap::TestSupport::TempDirectory;

/**
 * A library goes by the name of its file, and the files come in the order
 * asked for.
 */
TEST(InstalledLibrariesTest, FindsLibrariesByTheNamesOfTheirFiles)
{
    const TempDirectory temp;
    temp.writeFile("install/lib/liba.a", "");
    temp.writeFile("install/lib/libb.a", "");

    const auto found = findLibraries(temp.path(), { "b", "a" });

    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(*found, (std::vector<std::filesystem::path>{ temp.path() / "install/lib/libb.a", temp.path() / "install/lib/liba.a" }));
}

/**
 * A library whose file is named otherwise goes by the name of its target.
 */
TEST(InstalledLibrariesTest, FindsALibraryByTheNameOfItsTarget)
{
    const TempDirectory temp;
    writeProject(temp, "x", "set(CMAKE_DEBUG_POSTFIX d)\n");
    const BuildRequest request = requestFor(temp, "x", true);
    ASSERT_TRUE(buildAndInstall(request).has_value());

    const auto found = findLibraries(request.directory, { "x" });

    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(*found, (std::vector<std::filesystem::path>{ installDirectory(request.directory) / "lib/libxd.a" }));
}

/**
 * A name that is no static library is reported with those there are, be it
 * unknown or that of a target that builds another kind of file.
 */
TEST(InstalledLibrariesTest, ReportsANameWithoutAStaticLibrary)
{
    const TempDirectory temp;
    writeProject(temp, "x", "add_library(shared SHARED x.cpp)\ninstall(TARGETS shared LIBRARY DESTINATION lib)\n");
    const BuildRequest request = requestFor(temp, "x", true);
    ASSERT_TRUE(buildAndInstall(request).has_value());

    for (const std::string name : { "nothere", "shared" }) {
        const auto found = findLibraries(request.directory, { "x", name });
        ASSERT_FALSE(found.has_value()) << name;
        EXPECT_EQ(found.error().name, name);
        EXPECT_EQ(found.error().installed, (std::vector<std::string>{ "x" }));
    }
}

/**
 * A build that installed no library lists none.
 */
TEST(InstalledLibrariesTest, ListsNothingWithoutALibrary)
{
    const TempDirectory temp;

    const auto found = findLibraries(temp.path(), { "x" });

    ASSERT_FALSE(found.has_value());
    EXPECT_TRUE(found.error().installed.empty());
}
