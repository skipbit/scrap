#include "command/ToolchainInstallDiagnostic.h"

#include "command/FetchFailureHint.h"
#include "command/PrintableText.h"
#include "command/StatusWarningText.h"
#include "fetch/FetchErrorText.h"
#include "install/IngotInstaller.h"
#include "install/IngotUnpack.h"
#include "toolchain/IngotSelection.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

constexpr std::size_t ExamplesShown = 3;
constexpr std::string_view UpdateScrapHint = "hint: update scrap and run the command again\n";
constexpr std::string_view OneFileSystemHint = "hint: keep everything below the toolchains directory on one file system\n";

std::string firstFew(const std::vector<std::string>& names)
{
    std::string joined;
    for (std::size_t i = 0; i < std::min(names.size(), ExamplesShown); ++i) {
        if (i > 0) {
            joined += ", ";
        }
        joined += printableText(names[i]);
    }
    return joined;
}

/**
 * What stops the toolchain the index does not offer, after its name.
 */
std::string barrierText(const Toolchain::NoIngotForHost& fault)
{
    return "has no build for " + fault.environment;
}

std::string barrierText([[maybe_unused]] const Toolchain::NoLongerOffered& fault)
{
    return "is no longer provided";
}

std::string barrierText(const Toolchain::NeedsNewerGlibc& fault)
{
    return "needs glibc " + printableText(fault.required) + " or later; this host has " + printableText(fault.host);
}

std::string barrierText(const Toolchain::NeedsNewerScrap& fault)
{
    return "needs scrap " + printableText(fault.required) + " or later";
}

template <typename Fault>
std::string errorLine(const std::string_view specifier, const Fault& fault)
{
    return "error: '" + printableTypedEcho(specifier) + "' " + barrierText(fault) + "\n";
}

std::string errorLine(const std::string_view specifier, [[maybe_unused]] const Toolchain::NoMatchInIndex& fault)
{
    return "error: no toolchain matches '" + printableTypedEcho(specifier) + "'\n";
}

template <typename Fault>
std::string fixedErrorLine(const std::string_view name, const Fault& fault)
{
    return "error: '" + printableText(name) + "', which scrap.lock fixes, " + barrierText(fault) + "\n";
}

std::string fixedErrorLine(const std::string_view name, [[maybe_unused]] const Toolchain::NoMatchInIndex& fault)
{
    return "error: no toolchain matches '" + printableText(name) + "', which scrap.lock fixes\n";
}

std::string hintToInstall(const Toolchain::NoMatchInIndex& fault)
{
    if (! fault.versions.empty()) {
        return "hint: available versions include " + firstFew(fault.versions) + "\n";
    }
    if (! fault.families.empty()) {
        return "hint: available toolchains include " + firstFew(fault.families) + "\n";
    }
    return "hint: the toolchain index lists nothing to install\n";
}

std::string hintToInstall(const Toolchain::NoIngotForHost& fault)
{
    if (fault.versions.empty()) {
        return "hint: no version of it is built for this host\n";
    }
    return "hint: available versions for this host include " + firstFew(fault.versions) + "\n";
}

std::string hintToInstall(const Toolchain::NoLongerOffered& fault)
{
    if (! fault.alternative.has_value()) {
        return "hint: no other version of it can be installed on this host\n";
    }
    return anotherVersionHint(fault.family + "@" + *fault.alternative);
}

std::string hintToInstall([[maybe_unused]] const Toolchain::NeedsNewerGlibc& fault)
{
    return "hint: install an older version, or use a newer host\n";
}

std::string hintToInstall([[maybe_unused]] const Toolchain::NeedsNewerScrap& fault)
{
    return std::string{ UpdateScrapHint };
}

/**
 * How to move scrap.lock to a version that can be installed, when
 * @p namedBarrier stops every one that @p named, the name in scrap.toml,
 * covers, or nothing stops one of them.
 */
std::string hintToMoveLock(const std::string_view named, const std::optional<Toolchain::IngotSelectionFault>& namedBarrier)
{
    if (! namedBarrier.has_value()) {
        return "hint: run 'scrap toolchain install " + printableText(named)
               + "', then 'scrap update --toolchain' to move scrap.lock to the newest installed version scrap.toml names\n";
    }
    if (std::holds_alternative<Toolchain::NeedsNewerScrap>(*namedBarrier)) {
        return std::string{ UpdateScrapHint };
    }
    return "hint: name another version under [toolchain] in scrap.toml\n";
}

std::string cannotInstall(const std::string_view specifier, const std::string_view reason, const std::string_view hint)
{
    std::string text = "error: cannot install '" + printableTypedEcho(specifier) + "': " + printableText(reason) + "\n";
    text += hint;
    return text;
}

std::string render(const std::string_view specifier, const Install::IngotNotFetched& failure)
{
    return cannotInstall(specifier, Fetch::describeFetchError(failure.error), hintForFetchError(failure.error));
}

std::string render(const std::string_view specifier, [[maybe_unused]] const Install::IngotDoesNotMatch& failure)
{
    return "error: the download of '" + printableTypedEcho(specifier) + "' does not match the index\n" + std::string{ RetryHint };
}

std::string render(const std::string_view specifier, const Install::RegistryNotLocated& failure)
{
    return cannotInstall(specifier, "the index names the registry '" + failure.registry + "' and the tag '" + failure.tag + "', which do not say where its build is kept", RetryHint);
}

std::string render(const std::string_view specifier, const Install::RegistryAnswerUnusable& failure)
{
    return cannotInstall(specifier, "the registry answered '" + failure.url + "' with what scrap cannot use: " + failure.reason, RetryHint);
}

std::string render(const std::string_view specifier, const Install::IngotNotUnpacked& failure)
{
    return cannotInstall(specifier, failure.reason, hintForWriteFailure(failure.code));
}

std::string render(const std::string_view specifier, const Install::IngotNotPlaced& failure)
{
    std::string hint = (failure.code == std::errc::cross_device_link) ? std::string{ OneFileSystemHint } : hintForWriteFailure(failure.code);
    if (failure.previousKeptAt.has_value()) {
        hint = "hint: the toolchain that was installed is at '" + printablePath(*failure.previousKeptAt) + "'; move it back to '" + printablePath(failure.path)
               + "', since a later install removes it once it is a day old\n";
    }
    return cannotInstall(specifier, "cannot write '" + printablePath(failure.path) + "': " + failure.code.message(), hint);
}

}  // anonymous namespace

std::string renderSelectionFault(const std::string_view specifier, const Toolchain::IngotSelectionFault& fault)
{
    return std::visit([specifier](const auto& alternative) -> std::string {
        return errorLine(specifier, alternative) + hintToInstall(alternative);
    }, fault);
}

std::string renderFixedSelectionFault(const std::string_view name, const Toolchain::IngotSelectionFault& fault, const std::string_view named, const std::optional<Toolchain::IngotSelectionFault>& namedBarrier)
{
    const std::string error = std::visit([name](const auto& alternative) -> std::string {
        return fixedErrorLine(name, alternative);
    }, fault);
    if (const auto* needsNewerScrap = std::get_if<Toolchain::NeedsNewerScrap>(&fault); needsNewerScrap != nullptr) {
        return error + hintToInstall(*needsNewerScrap);
    }
    return error + hintToMoveLock(named, namedBarrier);
}

std::string renderInstallFailure(const std::string_view specifier, const Install::IngotInstallFailure& failure)
{
    return std::visit([specifier](const auto& alternative) -> std::string {
        return render(specifier, alternative);
    }, failure);
}

}  // namespace scrap::Command
