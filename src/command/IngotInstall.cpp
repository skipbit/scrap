#include "command/IngotInstall.h"

#include "command/PrintableText.h"
#include "command/ToolchainInstallDiagnostic.h"
#include "install/IngotInstaller.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/IngotSelection.h"

#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace scrap::Command {

bool installIngotReporting(const std::filesystem::path& scrapHome,
                           const Toolchain::SelectedIngot& selected,
                           const Toolchain::HostEnvironment& environment,
                           const std::optional<std::filesystem::path>& bundle,
                           const Install::ToolchainInPlace inPlace,
                           const std::string& failedText,
                           const std::string& shownName)
{
    const auto done = Install::installIngot({ .scrapHome = scrapHome,
                                              .selected = selected,
                                              .environment = environment,
                                              .certificateBundle = bundle,
                                              .inPlace = inPlace,
                                              .announce = [](const std::string_view step) {
        std::cerr << step << "\n";
    } });
    if (! done.has_value()) {
        std::cerr << renderInstallFailure(failedText, done.error());
        return false;
    }
    std::cerr << "Installed '" << shownName << "' at '" << printablePath(*done) << "'\n";
    return true;
}

}  // namespace scrap::Command
