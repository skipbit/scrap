#include "command/ToolchainLock.h"

#include "command/CompilerChoice.h"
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
#include "toolchain/ToolchainIndex.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace scrap::Command {

namespace {

using DigestsByHost = std::map<std::string, std::string>;

/**
 * @p integrity, a digest or a SHA-256, as a digest; nothing when it is
 * neither.
 */
std::optional<std::string> digestOf(const std::string& integrity)
{
    if (Digest::isSha256Digest(integrity)) {
        return integrity;
    }
    if (Digest::isSha256Hex(integrity)) {
        return Digest::sha256Digest(integrity);
    }
    return std::nullopt;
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
        if (auto digest = digestOf(Toolchain::integrityOf(ingot)); digest.has_value()) {
            digests.emplace(Toolchain::HostEnvironment{ .platform = ingot.platform, .arch = ingot.arch }.directoryName(), std::move(*digest));
        }
    }
    return digests;
}

/**
 * @p toolchain, which @p fixed fixes when there is one, as scrap.lock is to
 * hold it.
 */
std::expected<Project::LockedToolchain, std::string> lockedInstalled(const RuntimeEnvironment& env,
                                                                     const Project::LockedToolchain* fixed,
                                                                     const ToolchainInUse& toolchain)
{
    const std::string name = toolchain.name.text();
    const auto host = Toolchain::hostEnvironment();
    if (! host.has_value()) {
        return std::unexpected(renderNoToolchainForHost(ToolchainNamedIn::Project));
    }
    const auto installed = toolchain.integrity.and_then(digestOf);
    if (! installed.has_value()) {
        return std::unexpected(renderNoDigestRecorded(name));
    }
    const std::string hostName = host->directoryName();
    if (fixed == nullptr) {
        Project::LockedToolchain locked{ .name = name, .digests = digestsInSavedIndex(env, *host, toolchain.name) };
        locked.digests.insert_or_assign(hostName, *installed);
        return locked;
    }
    Project::LockedToolchain locked = *fixed;
    const auto [held, added] = locked.digests.emplace(hostName, *installed);
    if (! added && (held->second != *installed)) {
        const DigestsByHost listed = digestsInSavedIndex(env, *host, toolchain.name);
        const auto inIndex = listed.find(hostName);
        const bool canBeInstalled = (inIndex != listed.end()) && (inIndex->second == held->second);
        return std::unexpected(renderNotTheLockedBuild(name, *installed, held->second, canBeInstalled));
    }
    return locked;
}

}  // anonymous namespace

std::expected<std::optional<Project::LockedToolchain>, std::string> toolchainToLock(const RuntimeEnvironment& env,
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
        return Project::LockedToolchain{ .name = "system", .digests = {} };
    }
    const bool isFixed = (*chosen.source == ChoiceSource::FixedProject) && fixed.has_value();
    return lockedInstalled(env, isFixed ? &*fixed : nullptr, *chosen.toolchain);
}

}  // namespace scrap::Command
