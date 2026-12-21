#include "command/FixedToolchainInstall.h"

#include "command/DependencyOptions.h"
#include "command/DependencyResolution.h"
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
#include "toolchain/InstalledToolchain.h"
#include "toolchain/ScrapHomeLayout.h"
#include "toolchain/ToolchainSpecifier.h"
#include "toolchain/ToolchainVersion.h"

#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace scrap::Command {

namespace {

/**
 * The version @p fixed holds, as a specifier of that version alone, when the
 * build is to use it and it is not installed in @p scrapHome for @p host.
 */
std::optional<Toolchain::ToolchainSpecifier> fixedToInstall(const RuntimeEnvironment& env,
                                                            const std::optional<std::string>& named,
                                                            const Project::Lockfile& fixed,
                                                            const std::filesystem::path& scrapHome,
                                                            const Toolchain::HostEnvironment& host)
{
    const auto toolchain = namedAboveGlobalDefault(env, ProjectToolchain{ .named = named, .fixed = fixed.toolchain });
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
    const std::optional<Toolchain::ToolchainVersion>& version = specifier->version;
    if (! version.has_value()) {
        return std::nullopt;
    }
    const std::filesystem::path directory = Toolchain::toolchainDirectory(scrapHome, specifier->family, version->text(), host.directoryName());
    const auto record = Toolchain::usableInstallRecord(directory);
    if (! record.has_value() || record->has_value()) {
        return std::nullopt;
    }
    return *specifier;
}

}  // anonymous namespace

std::expected<void, int> installFixedToolchain(const RuntimeEnvironment& env,
                                               const std::optional<std::string>& named,
                                               const Project::Lockfile& fixed,
                                               const DependencyOptions& options)
{
    const auto scrapHome = requireScrapHome(env);
    const auto environment = Toolchain::hostEnvironment();
    if (! fixed.toolchain.has_value() || ! scrapHome.has_value() || ! environment.has_value()) {
        return {};
    }
    const auto specifier = fixedToInstall(env, named, fixed, *scrapHome, *environment);
    if (! specifier.has_value()) {
        return {};
    }
    const std::string& name = fixed.toolchain->name;
    if (options.offline) {
        std::cerr << renderFixedNeedsNetwork(name);
        return std::unexpected(1);
    }

    const auto bundle = Fetch::findCertificateBundle(env.certificateFile, Fetch::knownCertificateBundles());
    const Toolchain::InstallingHost host = installingHostOfScrap(*environment);
    const auto index = indexToInstallFrom(env, *scrapHome, host, bundle);
    if (! index.has_value()) {
        std::cerr << index.error();
        return std::unexpected(1);
    }
    const auto selected = Toolchain::selectIngot(*index, *specifier, host);
    if (! selected.has_value()) {
        std::cerr << renderSelectionFault(name, selected.error());
        return std::unexpected(1);
    }
    const std::string integrity = Toolchain::integrityOf(selected->ingot);
    const std::string listed = integrityDigest(integrity).value_or(integrity);
    const auto kept = keptLock(*fixed.toolchain, environment->directoryName(), listed);
    if (! kept.has_value()) {
        std::cerr << renderIndexNotTheLockedBuild(name, listed, kept.error());
        return std::unexpected(1);
    }
    if (const auto checked = checkLocked(fixed, Project::Lockfile{ .toolchain = *kept, .dependencies = fixed.dependencies }, options); ! checked.has_value()) {
        return std::unexpected(checked.error());
    }

    const auto done = Install::installIngot({ .scrapHome = *scrapHome,
                                              .selected = *selected,
                                              .environment = *environment,
                                              .certificateBundle = bundle,
                                              .announce = [](const std::string_view step) {
        std::cerr << step << "\n";
    } });
    if (! done.has_value()) {
        std::cerr << renderInstallFailure(name, done.error());
        return std::unexpected(1);
    }
    std::cerr << "Installed '" << printableText(name) << "' at '" << printablePath(*done) << "'\n";
    return {};
}

}  // namespace scrap::Command
