#include "command/driver/CurrentEnvironment.h"

#include "command/RuntimeEnvironment.h"
#include "command/RuntimeEnvironmentFactory.h"
#include "process/CurrentExecutable.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace scrap::Command {

namespace {

/**
 * The value of the environment variable @p name, empty when it is unset.
 */
std::string environmentVariable(const char* name)
{
    const char* value = std::getenv(name);
    return (value != nullptr) ? std::string{ value } : std::string{};
}

}  // anonymous namespace

RuntimeEnvironment currentRuntimeEnvironment()
{
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    if (ec) {
        cwd = ".";
    }

    return makeRuntimeEnvironment(ProcessInputs{
        .workingDirectory = cwd,
        .executable = Process::currentExecutable().value_or(std::filesystem::path{}),
        .scrapHome = environmentVariable("SCRAP_HOME"),
        .home = environmentVariable("HOME"),
        .path = environmentVariable("PATH"),
        .compiler = environmentVariable("CXX"),
        .cCompiler = environmentVariable("CC"),
        .toolchain = environmentVariable("SCRAP_TOOLCHAIN"),
        .toolchainIndex = environmentVariable("SCRAP_TOOLCHAIN_INDEX"),
        .certificateFile = environmentVariable("SSL_CERT_FILE"),
        .sdkRoot = environmentVariable("SDKROOT"),
    });
}

}  // namespace scrap::Command
