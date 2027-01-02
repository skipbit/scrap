#pragma once

#include "command/RuntimeEnvironment.h"

#include <filesystem>
#include <string>

namespace scrap::Command {

/**
 * @brief What the process was started with, as read from it: the working
 *        directory, the executable and the environment variables scrap reads,
 *        each empty when unset or unknown.
 */
struct ProcessInputs {
    std::filesystem::path workingDirectory;
    std::filesystem::path executable;  ///< The file the process runs, with symbolic links resolved.
    std::string scrapHome;             ///< SCRAP_HOME
    std::string home;                  ///< HOME
    std::string path;                  ///< PATH, colon-separated.
    std::string compiler;              ///< CXX
    std::string cCompiler;             ///< CC
    std::string toolchain;             ///< SCRAP_TOOLCHAIN
    std::string toolchainIndex;        ///< SCRAP_TOOLCHAIN_INDEX
    std::string certificateFile;       ///< SSL_CERT_FILE
    std::string sdkRoot;               ///< SDKROOT
};

/**
 * @brief Build a RuntimeEnvironment from what the process was started with.
 *
 * Pure function: every field is derived solely from @p inputs, without
 * reading environment variables or touching the filesystem. Callers (e.g.
 * main()) are responsible for reading them and for resolving the current
 * working directory.
 *
 * scrapHome is SCRAP_HOME when it is not empty, otherwise ".scrap" below
 * HOME when HOME is not empty, otherwise nothing. A relative path is taken
 * against the working directory, so scrapHome is absolute whenever the
 * working directory is: the same relative SCRAP_HOME names a different
 * directory in each directory a command is run from.
 *
 * executableDirectory is the directory of the executable, or nothing when the
 * executable is empty.
 *
 * Empty PATH segments (from leading, trailing, or doubled colons) are
 * skipped. CXX is carried as preferredCompiler, CC as preferredCCompiler,
 * and SCRAP_TOOLCHAIN as requestedToolchain.
 */
[[nodiscard]] RuntimeEnvironment makeRuntimeEnvironment(const ProcessInputs& inputs);

}  // namespace scrap::Command
