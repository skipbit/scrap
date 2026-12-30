#include "command/ToolchainLock.h"

#include "command/CompilerChoice.h"
#include "command/Diagnostic.h"
#include "command/InstallingHostOfScrap.h"
#include "command/RuntimeEnvironment.h"
#include "command/ScrapHome.h"
#include "command/ToolchainDiagnostic.h"
#include "command/ToolchainIndexLocation.h"
#include "command/ToolchainNaming.h"
#include "digest/DigestText.h"
#include "install/IndexCopy.h"
#include "project/Lockfile.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/IngotSelection.h"
#include "toolchain/InstalledToolchain.h"
#include "toolchain/ToolchainChoice.h"
#include "toolchain/ToolchainIndex.h"
#include "toolchain/ToolchainSpecifier.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace scrap::Command {

namespace {

/**
 * What scrap.lock holds for the compiler found on the system.
 */
Project::LockedToolchain lockedSystem()
{
    return Project::LockedToolchain{ .name = "system", .digests = {} };
}

/**
 * The digests the saved copy of the index has for the toolchain @p name, by
 * OS and architecture. There are none when no copy can be read.
 */
DigestsByHost digestsInSavedIndex(const RuntimeEnvironment& env, const Toolchain::HostEnvironment& host, const Toolchain::InstalledName& name)
{
    const auto scrapHome = requireScrapHome(env);
    if (! scrapHome.has_value()) {
        return {};
    }
    const auto saved = Install::readSavedIndex(*scrapHome, toolchainIndexUrl(env), installingHostOfScrap(host).scrapVersion);
    if (! saved.has_value()) {
        return {};
    }
    const std::optional<Install::SavedIndex>& copy = *saved;
    if (! copy.has_value()) {
        return {};
    }
    const Toolchain::ToolchainIndex& index = copy->index;
    const auto listed = std::ranges::find(index.toolchains, name.text(), &Toolchain::IndexedToolchain::text);
    if (listed == index.toolchains.end()) {
        return {};
    }
    DigestsByHost digests;
    for (const Toolchain::Ingot& ingot : listed->ingots) {
        if (auto digest = integrityDigest(Toolchain::integrityOf(ingot)); digest.has_value()) {
            digests.emplace(Toolchain::HostEnvironment{ .platform = ingot.platform, .arch = ingot.arch }.directoryName(), std::move(*digest));
        }
    }
    return digests;
}

/**
 * @p toolchain, which @p fixed fixes when there is one, as scrap.lock is to
 * hold it.
 */
std::expected<Project::LockedToolchain, Diagnostic> lockedInstalled(const RuntimeEnvironment& env,
                                                                    const Project::LockedToolchain* fixed,
                                                                    const ToolchainInUse& toolchain)
{
    const std::string name = toolchain.name.text();
    const auto host = Toolchain::hostEnvironment();
    if (! host.has_value()) {
        return std::unexpected(describeNoToolchainForHost(ToolchainNamedIn::Project));
    }
    const auto installed = toolchain.integrity.and_then(integrityDigest);
    if (! installed.has_value()) {
        return std::unexpected(describeNoDigestRecorded(name));
    }
    const std::string hostName = host->directoryName();
    if (fixed == nullptr) {
        return firstLock(name, digestsInSavedIndex(env, *host, toolchain.name), hostName, *installed);
    }
    const auto kept = keptLock(*fixed, hostName, *installed);
    if (! kept.has_value()) {
        const DigestsByHost listed = digestsInSavedIndex(env, *host, toolchain.name);
        const auto inIndex = listed.find(hostName);
        const bool canBeInstalled = (inIndex != listed.end()) && (inIndex->second == kept.error());
        return std::unexpected(describeNotTheLockedBuild(name, *installed, kept.error(), canBeInstalled));
    }
    return *kept;
}

}  // anonymous namespace

std::optional<std::string> integrityDigest(const std::string& integrity)
{
    if (Digest::isSha256Digest(integrity)) {
        return integrity;
    }
    if (Digest::isSha256Hex(integrity)) {
        return Digest::sha256Digest(integrity);
    }
    return std::nullopt;
}

std::optional<std::string> digestForHost(const Project::LockedToolchain& toolchain, const std::string& hostName)
{
    const auto found = toolchain.digests.find(hostName);
    if (found == toolchain.digests.end()) {
        return std::nullopt;
    }
    return found->second;
}

Project::LockedToolchain firstLock(std::string name, DigestsByHost indexDigests, const std::string& hostName, const std::string& installedDigest)
{
    indexDigests.insert_or_assign(hostName, installedDigest);
    return Project::LockedToolchain{ .name = std::move(name), .digests = std::move(indexDigests) };
}

std::expected<Project::LockedToolchain, std::string> keptLock(const Project::LockedToolchain& fixed, const std::string& hostName, const std::string& installedDigest)
{
    const auto held = digestForHost(fixed, hostName);
    if (held.has_value() && (*held != installedDigest)) {
        return std::unexpected(*held);
    }
    Project::LockedToolchain kept = fixed;
    kept.digests.emplace(hostName, installedDigest);
    return kept;
}

Project::LockedToolchain movedLock(Project::LockedToolchain newest, const Project::LockedToolchain& fixed, const std::string& hostName)
{
    const auto held = digestForHost(fixed, hostName);
    const bool isAnotherBuild = held.has_value() && (held != digestForHost(newest, hostName));
    if ((newest.name == fixed.name) && ! isAnotherBuild) {
        newest.digests.insert(fixed.digests.begin(), fixed.digests.end());
    }
    return newest;
}

std::expected<std::optional<Project::LockedToolchain>, Diagnostic> toolchainToLock(const RuntimeEnvironment& env,
                                                                                   const std::optional<Project::LockedToolchain>& fixed,
                                                                                   const ChosenCompiler& chosen)
{
    if (! chosen.source.has_value()) {
        return std::nullopt;
    }
    switch (*chosen.source) {
    case ChoiceSource::Variable:
    case ChoiceSource::VariableOverProject:
        return fixed;
    case ChoiceSource::GlobalDefault:
        return std::nullopt;
    case ChoiceSource::Project:
    case ChoiceSource::FixedProject:
        break;
    }
    if (! chosen.toolchain.has_value()) {
        return lockedSystem();
    }
    const bool isFixed = (*chosen.source == ChoiceSource::FixedProject) && fixed.has_value();
    return lockedInstalled(env, isFixed ? &*fixed : nullptr, *chosen.toolchain);
}

std::optional<Diagnostic> whyNotTheFixedBuild(const RuntimeEnvironment& env, const Project::LockedToolchain& fixed, const ToolchainInUse& installed)
{
    auto locked = lockedInstalled(env, &fixed, installed);
    return locked.has_value() ? std::nullopt : std::optional{ std::move(locked.error()) };
}

std::expected<Project::LockedToolchain, Diagnostic> newestToolchainToLock(const RuntimeEnvironment& env,
                                                                          const std::string& named,
                                                                          const std::optional<Project::LockedToolchain>& fixed)
{
    const auto choice = Toolchain::parseToolchainChoice(named);
    if (! choice.has_value()) {
        return std::unexpected(describeNotASpecifier(named, choice.error()));
    }
    const auto* specifier = std::get_if<Toolchain::ToolchainSpecifier>(&*choice);
    if (specifier == nullptr) {
        return lockedSystem();
    }
    const auto scrapHome = requireScrapHome(env);
    if (! scrapHome.has_value()) {
        return std::unexpected(scrapHome.error());
    }
    const auto newest = Toolchain::findInstalledToolchainForHost(*scrapHome, *specifier);
    if (! newest.has_value()) {
        return std::unexpected(describeInstalledToolchainFault(named, ToolchainNamedIn::Project, newest.error()));
    }
    const auto locked = lockedInstalled(env, nullptr, ToolchainInUse{ .name = { .family = newest->family, .version = newest->version }, .integrity = newest->ingotIntegrity });
    const auto host = Toolchain::hostEnvironment();
    if (! locked.has_value() || ! fixed.has_value() || ! host.has_value()) {
        return locked;
    }
    return movedLock(*locked, *fixed, host->directoryName());
}

}  // namespace scrap::Command
