#include "command/ToolchainInstallCommandHandler.h"

#include "command/Diagnostic.h"
#include "command/IngotInstall.h"
#include "command/InstallingHostOfScrap.h"
#include "command/InvocationContext.h"
#include "command/ParsedOptions.h"
#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"
#include "command/ScrapHome.h"
#include "command/StatusWarningText.h"
#include "command/ToolchainDiagnostic.h"
#include "command/ToolchainIndexToInstall.h"
#include "command/ToolchainInstallDiagnostic.h"
#include "fetch/CertificateBundle.h"
#include "install/IngotInstaller.h"
#include "toolchain/GlobalConfigFile.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/IngotSelection.h"
#include "toolchain/InstallRecord.h"
#include "toolchain/InstalledToolchain.h"
#include "toolchain/ScrapHomeLayout.h"
#include "toolchain/ToolchainChoice.h"
#include "toolchain/ToolchainIndex.h"
#include "toolchain/ToolchainSpecifier.h"
#include "toolchain/ToolchainVersion.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace scrap::Command {

namespace {

bool asksToReplace(const ParsedOptions& options)
{
    return isGiven(options, ForceOption);
}

/**
 * Make @p name the global default when there is none, which @p current says.
 *
 * @return Whether it went without a failure, which was then reported.
 */
bool selectWhenNoneIs(const std::filesystem::path& scrapHome, const std::optional<std::string>& current, const std::string& name)
{
    if (current.has_value()) {
        return true;
    }
    const std::filesystem::path file = Toolchain::globalConfigFile(scrapHome);
    if (auto written = Toolchain::writeGlobalDefaultFile(file, name); ! written.has_value()) {
        std::cerr << renderGlobalConfigFileError(file, written.error());
        return false;
    }
    std::cerr << "Selected '" << name << "' as the global default, since no toolchain was selected\n";
    return true;
}

void sayInstalled(const std::string& name, const std::filesystem::path& directory)
{
    std::cerr << "'" << name << "' is already installed at '" << printablePath(directory) << "'\n";
}

/**
 * Report that @p name is installed in @p directory, and whether the index now
 * lists another build of it than @p integrity.
 */
void reportInstalled(const std::string& name, const std::filesystem::path& directory, const Toolchain::InstallRecord& record, const std::string& integrity)
{
    sayInstalled(name, directory);
    const std::optional<std::string>& recorded = record.ingotIntegrity;
    if (recorded.has_value() && (*recorded != integrity)) {
        std::cerr << "warning: the index now lists a different build of '" << name << "'\n"
                  << "hint: run 'scrap toolchain install --force " << name << "' to replace it\n";
    }
}

/**
 * The specifier @p text holds, or the report that it names nothing to install.
 */
std::expected<Toolchain::ToolchainSpecifier, Diagnostic> specifierToInstall(const std::string& text)
{
    const auto choice = Toolchain::parseToolchainChoice(text);
    if (! choice.has_value()) {
        return std::unexpected(describeNotInstallable(text, choice.error()));
    }
    const auto* specifier = std::get_if<Toolchain::ToolchainSpecifier>(&*choice);
    if (specifier == nullptr) {
        return std::unexpected(describeNotInstallable(text, "it names the compiler found on the system"));
    }
    return *specifier;
}

/**
 * What @p index offers for @p specifier on @p host, or the report of why it
 * offers nothing.
 */
std::expected<Toolchain::SelectedIngot, std::string> chooseIngot(const Toolchain::ToolchainIndex& index,
                                                                 const Toolchain::InstallingHost& host,
                                                                 const std::string& text,
                                                                 const Toolchain::ToolchainSpecifier& specifier)
{
    auto selected = Toolchain::selectIngot(index, specifier, host);
    if (! selected.has_value()) {
        return std::unexpected(renderSelectionFault(text, selected.error()));
    }
    return std::move(*selected);
}

/**
 * Say @p warning of @p installed, and select it when no toolchain is selected.
 *
 * @return Whether the selection went without a failure.
 */
bool settleOn(const std::filesystem::path& scrapHome,
              const std::optional<std::string>& current,
              const std::string& warning,
              const Toolchain::InstalledName& installed)
{
    std::cerr << warning;
    return selectWhenNoneIs(scrapHome, current, installed.text());
}

/**
 * The toolchain @p specifier names version and all, when that one is
 * installed, so that what the index says of it does not matter.
 *
 * @return The toolchain, nothing when it is not installed, or why it cannot
 *         be used.
 */
std::expected<std::optional<Toolchain::InstalledName>, Toolchain::UnusableInstalled> reportExactlyInstalled(const std::filesystem::path& scrapHome,
                                                                                                            const Toolchain::HostEnvironment& environment,
                                                                                                            const Toolchain::ToolchainSpecifier& specifier)
{
    if (! specifier.version.has_value()) {
        return std::nullopt;
    }
    Toolchain::InstalledName installed{ .family = specifier.family, .version = *specifier.version };
    const std::filesystem::path directory = Toolchain::toolchainDirectory(scrapHome, installed.family, installed.version.text(), environment.directoryName());
    const auto record = Toolchain::usableInstallRecord(directory);
    if (! record.has_value()) {
        return std::unexpected(record.error());
    }
    if (! record->has_value()) {
        return std::nullopt;
    }
    sayInstalled(installed.text(), directory);
    return installed;
}

/**
 * Install @p selected, unless it is there and @p replace does not ask for that.
 *
 * @return Whether that went without a failure, which was then reported.
 */
bool bringIn(const std::filesystem::path& scrapHome,
             const Toolchain::HostEnvironment& environment,
             const std::optional<std::filesystem::path>& bundle,
             const std::string& text,
             const Toolchain::SelectedIngot& selected,
             const bool replace)
{
    const std::string name = Toolchain::InstalledName{ .family = selected.family, .version = selected.version }.text();
    const std::filesystem::path directory = Toolchain::toolchainDirectory(scrapHome, selected.family, selected.version.text(), environment.directoryName());
    std::optional<Toolchain::InstallRecord> installed;
    if (! replace) {
        auto read = Toolchain::usableInstallRecord(directory);
        if (! read.has_value()) {
            std::cerr << renderDiagnostic(describeUnusableInstalled(text, read.error()));
            return false;
        }
        installed = std::move(*read);
    }
    if (installed.has_value()) {
        reportInstalled(name, directory, *installed, Toolchain::integrityOf(selected.ingot));
        return true;
    }
    const auto inPlace = replace ? Install::ToolchainInPlace::Replaced : Install::ToolchainInPlace::KeptWhenUsable;
    return installIngotReporting(scrapHome, selected, environment, bundle, inPlace, text, name);
}

}  // anonymous namespace

int ToolchainInstallCommandHandler::execute(const InvocationContext& ctx)
{
    // The parser requires the specifier, so the first positional is there.
    const std::string text = ctx.options.positional.empty() ? std::string{} : ctx.options.positional.front();
    const auto specifier = specifierToInstall(text);
    if (! specifier.has_value()) {
        std::cerr << renderDiagnostic(specifier.error());
        return 1;
    }

    const auto scrapHome = requireScrapHome(*ctx.env);
    if (! scrapHome.has_value()) {
        std::cerr << renderDiagnostic(scrapHome.error());
        return 1;
    }
    const std::filesystem::path configFile = Toolchain::globalConfigFile(*scrapHome);
    const auto current = Toolchain::readGlobalDefaultFile(configFile);
    if (! current.has_value()) {
        std::cerr << renderGlobalConfigFileError(configFile, current.error());
        return 1;
    }
    const auto environment = Toolchain::hostEnvironment();
    if (! environment.has_value()) {
        std::cerr << renderDiagnostic(describeNoToolchainForHost(ToolchainNamedIn::CommandLine));
        return 1;
    }

    const auto bundle = Fetch::findCertificateBundle(ctx.env->certificateFile, Fetch::knownCertificateBundles());
    const Toolchain::InstallingHost host = installingHostOfScrap(*environment);
    const auto index = indexToInstallFrom(*ctx.env, *scrapHome, host, bundle);
    const auto selected = index.and_then([&host, &text, &specifier](const Toolchain::ToolchainIndex& known) {
        return chooseIngot(known, host, text, *specifier);
    });
    const auto warningOf = [&index, &host](const Toolchain::InstalledName& installed) {
        return index.transform([&](const Toolchain::ToolchainIndex& known) {
            return renderStatusWarningOf(known, installed.family, installed.version, host);
        }).value_or(std::string{});
    };
    if (! selected.has_value()) {
        if (! asksToReplace(ctx.options)) {
            const auto found = reportExactlyInstalled(*scrapHome, *environment, *specifier);
            if (! found.has_value()) {
                std::cerr << renderUnusableInstalledWarning(found.error());
            } else if (const std::optional<Toolchain::InstalledName>& installed = *found; installed.has_value()) {
                return settleOn(*scrapHome, *current, warningOf(*installed), *installed) ? 0 : 1;
            }
        }
        std::cerr << selected.error();
        return 1;
    }

    if (! bringIn(*scrapHome, *environment, bundle, text, *selected, asksToReplace(ctx.options))) {
        return 1;
    }
    const Toolchain::InstalledName installed{ .family = selected->family, .version = selected->version };
    return settleOn(*scrapHome, *current, warningOf(installed), installed) ? 0 : 1;
}

}  // namespace scrap::Command
