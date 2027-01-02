#include "command/ToolchainIndexToInstall.h"

#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolchainIndexDiagnostic.h"
#include "command/ToolchainIndexLocation.h"
#include "install/IndexCopy.h"
#include "toolchain/IngotSelection.h"
#include "toolchain/ToolchainIndex.h"

#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

namespace scrap::Command {

std::expected<Toolchain::ToolchainIndex, std::string> indexToInstallFrom(const RuntimeEnvironment& env,
                                                                         const std::filesystem::path& scrapHome,
                                                                         const Toolchain::InstallingHost& host,
                                                                         const std::optional<std::filesystem::path>& bundle)
{
    auto obtained = Install::obtainIndex(scrapHome, Install::IndexSource{ .location = toolchainIndexLocation(env), .certificateBundle = bundle }, host.scrapVersion);
    if (! obtained.has_value()) {
        return std::unexpected(renderIndexFault(obtained.error()));
    }
    const std::optional<Install::CopyStandingIn>& standIn = obtained->standIn;
    if (standIn.has_value()) {
        std::cerr << "warning: " << printableText(standIn->reason) << "\n"
                  << "warning: cannot fetch the toolchain index; using the copy fetched at " << fetchTimeText(standIn->fetchedAt) << "\n";
    }
    return std::move(obtained->index);
}

}  // namespace scrap::Command
