#include "command/ToolchainLock.h"

#include "command/CompilerChoice.h"
#include "command/Diagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolchainDiagnostic.h"
#include "project/Lockfile.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/InstalledToolchain.h"
#include "toolchain/ToolchainVersion.h"

#include <gtest/gtest.h>

#include <expected>
#include <optional>
#include <string>

using namespace scrap::Command;
using scrap::Project::LockedToolchain;
using scrap::Toolchain::HostEnvironment;
using scrap::Toolchain::InstalledName;
using scrap::Toolchain::ToolchainVersion;

namespace {

const std::string Host = "linux-x86_64";
const HostEnvironment LinuxHost{ .platform = "linux", .arch = "x86_64" };

InstalledName installedGcc()
{
    return InstalledName{ .family = "gcc", .version = ToolchainVersion::parse("15.2.0").value() };
}

/**
 * What toolchainToLock() makes of a build whose compiler came from @p source,
 * given @p fixed. These choices need no toolchain installed.
 */
std::optional<LockedToolchain> lockedFor(const std::optional<ChoiceSource> source, const std::optional<LockedToolchain>& fixed)
{
    const RuntimeEnvironment env;
    const ChosenCompiler chosen{ .compiler = {},
                                 .runtimeLibraryDirectories = {},
                                 .arguments = {},
                                 .toolchain = std::nullopt,
                                 .source = source,
                                 .announcement = {},
                                 .cCompiler = std::nullopt };
    return toolchainToLock(env, fixed, chosen).value();
}

}  // namespace

/**
 * The digest of a host is read from what the toolchain fixes; a host it does
 * not fix has none.
 */
TEST(ToolchainLockTest, ReadsTheDigestOfAHost)
{
    const LockedToolchain toolchain{ .name = "gcc@15.2.0", .digests = { { Host, "sha256:a" } } };

    EXPECT_EQ(digestForHost(toolchain, Host), std::optional<std::string>{ "sha256:a" });
    EXPECT_EQ(digestForHost(toolchain, "darwin-aarch64"), std::nullopt);
}

/**
 * The installed build wins over the index for this host.
 */
TEST(ToolchainLockTest, FirstLockPrefersTheInstalledDigestOverTheIndex)
{
    const LockedToolchain locked = firstLock("gcc@15.2.0", { { Host, "sha256:index" } }, Host, "sha256:installed");

    EXPECT_EQ(locked.name, "gcc@15.2.0");
    EXPECT_EQ(locked.digests, (DigestsByHost{ { Host, "sha256:installed" } }));
}

/**
 * The digests the index has for other hosts are kept.
 */
TEST(ToolchainLockTest, FirstLockKeepsTheDigestsOfOtherHosts)
{
    const LockedToolchain locked = firstLock("gcc@15.2.0", { { "darwin-aarch64", "sha256:mac" } }, Host, "sha256:installed");

    EXPECT_EQ(locked.digests, (DigestsByHost{ { "darwin-aarch64", "sha256:mac" }, { Host, "sha256:installed" } }));
}

/**
 * A host the index does not list is fixed with the installed digest alone.
 */
TEST(ToolchainLockTest, FirstLockWithNoIndexFixesTheInstalledDigestAlone)
{
    const LockedToolchain locked = firstLock("gcc@15.2.0", {}, Host, "sha256:installed");

    EXPECT_EQ(locked.digests, (DigestsByHost{ { Host, "sha256:installed" } }));
}

/**
 * A toolchain with no digest for this host gains the installed one, and its
 * other digests stay.
 */
TEST(ToolchainLockTest, WithDigestAddsTheDigestOfAHostItLacks)
{
    const LockedToolchain fixed{ .name = "gcc@15.2.0", .digests = { { "darwin-aarch64", "sha256:mac" } } };

    const LockedToolchain kept = withDigest(fixed, Host, "sha256:installed");

    EXPECT_EQ(kept.name, "gcc@15.2.0");
    EXPECT_EQ(kept.digests, (DigestsByHost{ { "darwin-aarch64", "sha256:mac" }, { Host, "sha256:installed" } }));
}

/**
 * The digest the toolchain already holds for the host leaves it as it is.
 */
TEST(ToolchainLockTest, WithDigestLeavesTheSameBuildAsItIs)
{
    const LockedToolchain fixed{ .name = "gcc@15.2.0", .digests = { { Host, "sha256:a" } } };

    EXPECT_EQ(withDigest(fixed, Host, "sha256:a"), fixed);
}

/**
 * The digest of an install is the one its record holds, also when it holds the
 * SHA-256 alone.
 */
TEST(ToolchainLockTest, RecordedDigestReadsTheRecordOfTheInstall)
{
    const std::string hex(64, 'a');

    const auto digest = recordedDigest(ToolchainInUse{ .name = installedGcc(), .integrity = hex });

    ASSERT_TRUE(digest.has_value());
    EXPECT_EQ(*digest, "sha256:" + hex);
}

/**
 * An install whose record holds no digest is reported.
 */
TEST(ToolchainLockTest, RecordedDigestReportsAnInstallWithoutOne)
{
    const auto digest = recordedDigest(ToolchainInUse{ .name = installedGcc(), .integrity = std::nullopt });

    ASSERT_FALSE(digest.has_value());
    EXPECT_EQ(renderAsError(digest.error()), renderAsError(describeNoDigestRecorded("gcc@15.2.0")));
}

/**
 * The installed build that is the one fixed leaves the toolchain as it is.
 */
TEST(ToolchainLockTest, TakesTheBuildThatIsFixed)
{
    const LockedToolchain fixed{ .name = "gcc@15.2.0", .digests = { { Host, "sha256:a" } } };

    const auto kept = fixedWithInstalledBuild(RuntimeEnvironment{}, LinuxHost, fixed, installedGcc(), "sha256:a");

    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(*kept, fixed);
}

/**
 * Any build is taken when no digest is fixed for this host, and its digest is
 * added beside those of other hosts.
 */
TEST(ToolchainLockTest, TakesAnyBuildWhenTheHostHasNoDigest)
{
    const LockedToolchain fixed{ .name = "gcc@15.2.0", .digests = { { "darwin-aarch64", "sha256:mac" } } };

    const auto kept = fixedWithInstalledBuild(RuntimeEnvironment{}, LinuxHost, fixed, installedGcc(), "sha256:a");

    ASSERT_TRUE(kept.has_value());
    EXPECT_EQ(kept->name, "gcc@15.2.0");
    EXPECT_EQ(kept->digests, (DigestsByHost{ { "darwin-aarch64", "sha256:mac" }, { Host, "sha256:a" } }));
}

/**
 * Another build than the one fixed is reported with both digests.
 */
TEST(ToolchainLockTest, ReportsAnotherBuildThanTheOneFixed)
{
    const LockedToolchain fixed{ .name = "gcc@15.2.0", .digests = { { Host, "sha256:a" } } };

    const auto kept = fixedWithInstalledBuild(RuntimeEnvironment{}, LinuxHost, fixed, installedGcc(), "sha256:b");

    ASSERT_FALSE(kept.has_value());
    EXPECT_EQ(renderAsError(kept.error()), renderAsError(describeNotTheLockedBuild("gcc@15.2.0", "sha256:b", "sha256:a", false)));
}

/**
 * Moving within one version keeps the digests of other hosts the index lacks,
 * also when this host had none, and takes those it has.
 */
TEST(ToolchainLockTest, MovedLockKeepsTheOtherHostsOfTheSameVersion)
{
    const LockedToolchain newest{ .name = "gcc@15.2.0", .digests = { { "linux-aarch64", "sha256:index" }, { Host, "sha256:a" } } };
    const DigestsByHost all{ { "darwin-aarch64", "sha256:mac" }, { "linux-aarch64", "sha256:index" }, { Host, "sha256:a" } };
    const LockedToolchain withoutThisHost{ .name = "gcc@15.2.0", .digests = { { "darwin-aarch64", "sha256:mac" }, { "linux-aarch64", "sha256:old" } } };
    LockedToolchain sameBuild = withoutThisHost;
    sameBuild.digests.emplace(Host, "sha256:a");

    EXPECT_EQ(movedLock(newest, withoutThisHost, Host).digests, all);
    EXPECT_EQ(movedLock(newest, sameBuild, Host).digests, all);
}

/**
 * The digests of another build, or of another version, are left out.
 */
TEST(ToolchainLockTest, MovedLockLeavesOutTheDigestsOfAnotherBuild)
{
    const LockedToolchain newest{ .name = "gcc@15.2.0", .digests = { { Host, "sha256:a" } } };

    EXPECT_EQ(movedLock(newest, LockedToolchain{ .name = "gcc@15.2.0", .digests = { { "darwin-aarch64", "sha256:mac" }, { Host, "sha256:b" } } }, Host), newest);
    EXPECT_EQ(movedLock(newest, LockedToolchain{ .name = "gcc@15.1.0", .digests = { { "darwin-aarch64", "sha256:mac" } } }, Host), newest);
}

/**
 * A toolchain that SCRAP_TOOLCHAIN names is built with, and scrap.lock keeps
 * what it fixed.
 */
TEST(ToolchainLockTest, ToolchainFromTheVariableLeavesTheFixedOneAsItIs)
{
    const std::optional<LockedToolchain> fixed = LockedToolchain{ .name = "gcc@15.2.0", .digests = { { Host, "sha256:a" } } };

    EXPECT_EQ(lockedFor(ChoiceSource::Variable, fixed), fixed);
    EXPECT_EQ(lockedFor(ChoiceSource::VariableOverProject, fixed), fixed);
    EXPECT_EQ(lockedFor(ChoiceSource::Variable, std::nullopt), std::nullopt);
}

/**
 * The global default and no choice at all are no toolchain of the project.
 */
TEST(ToolchainLockTest, GlobalDefaultAndNoChoiceFixNothing)
{
    const std::optional<LockedToolchain> fixed = LockedToolchain{ .name = "gcc@15.2.0", .digests = { { Host, "sha256:a" } } };

    EXPECT_EQ(lockedFor(ChoiceSource::GlobalDefault, fixed), std::nullopt);
    EXPECT_EQ(lockedFor(std::nullopt, fixed), std::nullopt);
}

/**
 * The compiler of the system, which the project names, is fixed by its name
 * alone.
 */
TEST(ToolchainLockTest, SystemIsFixedByNameAlone)
{
    const auto locked = lockedFor(ChoiceSource::Project, std::nullopt);

    ASSERT_TRUE(locked.has_value());
    EXPECT_EQ(locked->name, "system");
    EXPECT_TRUE(locked->digests.empty());
}
