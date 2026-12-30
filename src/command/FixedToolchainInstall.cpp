#include "command/FixedToolchainInstall.h"

#include "command/CompilerChoice.h"
#include "command/DependencyOptions.h"
#include "command/DependencyResolution.h"
#include "command/Diagnostic.h"
#include "command/IngotInstall.h"
#include "command/InstallingHostOfScrap.h"
#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"
#include "command/ScrapHome.h"
#include "command/ToolchainDiagnostic.h"
#include "command/ToolchainIndexToInstall.h"
#include "command/ToolchainInstallDiagnostic.h"
#include "command/ToolchainLock.h"
#include "command/ToolchainNaming.h"
#include "fetch/CertificateBundle.h"
#include "install/IngotInstaller.h"
#include "project/Lockfile.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/IngotSelection.h"
#include "toolchain/InstallRecord.h"
#include "toolchain/InstalledToolchain.h"
#include "toolchain/ScrapHomeLayout.h"
#include "toolchain/ToolchainIndex.h"
#include "toolchain/ToolchainSpecifier.h"
#include "toolchain/ToolchainVersion.h"

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace scrap::Command {

namespace {

/**
 * The toolchain @p fixed holds, when the build is to use it: @p named names
 * it, and the environment names no other.
 */
std::optional<Toolchain::InstalledName> fixedInUse(const RuntimeEnvironment& env, const std::string& named, const Project::LockedToolchain& fixed)
{
    const auto toolchain = namedAboveGlobalDefault(env, ProjectToolchain{ .named = named, .fixed = fixed });
    if (! toolchain.has_value()) {
        return std::nullopt;
    }
    const std::optional<NamedToolchain>& chosen = *toolchain;
    if (! chosen.has_value() || (chosen->source != ChoiceSource::FixedProject)) {
        return std::nullopt;
    }
    const auto* specifier = std::get_if<Toolchain::ToolchainSpecifier>(&chosen->choice);
    if (specifier == nullptr) {
        return std::nullopt;
    }
    return specifier->version.transform([specifier](const Toolchain::ToolchainVersion& version) {
        return Toolchain::InstalledName{ .family = specifier->family, .version = version };
    });
}

/// Whether the build scrap.lock fixes is installed.
enum class FixedBuild : std::uint8_t {
    Missing,  ///< No build of the version is installed.
    InPlace   ///< It is installed and can be used.
};

/**
 * Whether the build @p fixed holds of the toolchain @p name is installed in
 * @p scrapHome for @p host, or what to report of one that is installed and is
 * another build or cannot be used.
 */
std::expected<FixedBuild, Diagnostic> lookForFixedBuild(const RuntimeEnvironment& env,
                                                        const Project::LockedToolchain& fixed,
                                                        const Toolchain::InstalledName& name,
                                                        const std::filesystem::path& scrapHome,
                                                        const Toolchain::HostEnvironment& host)
{
    const std::filesystem::path directory = Toolchain::toolchainDirectory(scrapHome, name.family, name.version.text(), host.directoryName());
    const auto record = Toolchain::usableInstallRecord(directory);
    if (! record.has_value()) {
        return std::unexpected(describeUnusableInstalled(fixed.name, record.error()));
    }
    const std::optional<Toolchain::InstallRecord>& installed = *record;
    if (! installed.has_value()) {
        return FixedBuild::Missing;
    }
    const auto digest = recordedDigest(ToolchainInUse{ .name = name, .integrity = installed->ingotIntegrity });
    if (! digest.has_value()) {
        return std::unexpected(digest.error());
    }
    if (auto difference = whyNotTheFixedBuild(env, host, fixed, name, *digest); difference.has_value()) {
        return std::unexpected(std::move(*difference));
    }
    return FixedBuild::InPlace;
}

/**
 * What stops every version of @p index that @p named, the name in scrap.toml,
 * covers being installed on @p host, or nothing when one can be.
 */
std::optional<Toolchain::IngotSelectionFault> barrierToNamed(const Toolchain::ToolchainIndex& index, const std::string& named, const Toolchain::InstallingHost& host)
{
    const auto specifier = Toolchain::parseToolchainSpecifier(named);
    if (! specifier.has_value()) {
        return Toolchain::NoMatchInIndex{};
    }
    const auto selected = Toolchain::selectIngot(index, *specifier, host);
    return selected.has_value() ? std::nullopt : std::optional{ selected.error() };
}

/**
 * The ingot of exactly @p toolchain the toolchain index, fetched again, offers
 * for @p host. Reports why it offers none, calling the toolchain @p name and
 * what scrap.toml names @p named.
 */
std::expected<Toolchain::SelectedIngot, int> ingotToInstall(const RuntimeEnvironment& env,
                                                            const std::filesystem::path& scrapHome,
                                                            const Toolchain::InstallingHost& host,
                                                            const std::optional<std::filesystem::path>& bundle,
                                                            const Toolchain::InstalledName& toolchain,
                                                            const std::string& name,
                                                            const std::string& named)
{
    const auto index = indexToInstallFrom(env, scrapHome, host, bundle);
    if (! index.has_value()) {
        std::cerr << index.error();
        return std::unexpected(1);
    }
    auto selected = Toolchain::selectIngot(*index, Toolchain::ToolchainSpecifier{ .family = toolchain.family, .version = toolchain.version, .exact = true }, host);
    if (! selected.has_value()) {
        std::cerr << renderFixedSelectionFault(name, selected.error(), named, barrierToNamed(*index, named, host));
        return std::unexpected(1);
    }
    return std::move(*selected);
}

}  // anonymous namespace

std::expected<std::optional<Project::LockedToolchain>, int> installFixedToolchain(const RuntimeEnvironment& env,
                                                                                  const ToolchainVariable variable,
                                                                                  const std::optional<std::string>& named,
                                                                                  const Project::Lockfile& fixed,
                                                                                  const DependencyOptions& options)
{
    const auto scrapHome = requireScrapHome(env);
    const auto environment = Toolchain::hostEnvironment();
    if (! named.has_value() || ! fixed.toolchain.has_value() || ! scrapHome.has_value() || ! environment.has_value()) {
        return std::nullopt;
    }
    RuntimeEnvironment choosing = env;
    if (variable == ToolchainVariable::PassedOver) {
        choosing.requestedToolchain.clear();
    }
    const auto toolchain = fixedInUse(choosing, *named, *fixed.toolchain);
    if (! toolchain.has_value()) {
        return std::nullopt;
    }
    const auto found = lookForFixedBuild(env, *fixed.toolchain, *toolchain, *scrapHome, *environment);
    if (! found.has_value()) {
        std::cerr << renderDiagnostic(found.error());
        return std::unexpected(1);
    }
    if (*found == FixedBuild::InPlace) {
        return std::nullopt;
    }
    const std::string& name = fixed.toolchain->name;
    if (options.offline) {
        std::cerr << renderFixedNeedsNetwork(name);
        return std::unexpected(1);
    }

    const auto bundle = Fetch::findCertificateBundle(env.certificateFile, Fetch::knownCertificateBundles());
    const auto selected = ingotToInstall(env, *scrapHome, installingHostOfScrap(*environment), bundle, *toolchain, name, *named);
    if (! selected.has_value()) {
        return std::unexpected(selected.error());
    }
    const std::string integrity = Toolchain::integrityOf(selected->ingot);
    const std::string listed = integrityDigest(integrity).value_or(integrity);
    const std::string hostName = environment->directoryName();
    const auto held = digestForHost(*fixed.toolchain, hostName);
    if (held.has_value() && (*held != listed)) {
        std::cerr << renderIndexNotTheLockedBuild(name, listed, *held);
        return std::unexpected(1);
    }
    Project::LockedToolchain kept = withDigest(*fixed.toolchain, hostName, listed);
    Project::Lockfile after = fixed;
    after.toolchain = kept;
    if (const auto checked = checkLocked(fixed, after, options); ! checked.has_value()) {
        return std::unexpected(checked.error());
    }

    if (! installIngotReporting(*scrapHome, *selected, *environment, bundle, Install::ToolchainInPlace::KeptWhenUsable, name, printableText(name))) {
        return std::unexpected(1);
    }
    return kept;
}

}  // namespace scrap::Command
