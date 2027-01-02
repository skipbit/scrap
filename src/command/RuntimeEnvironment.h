#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace scrap::Command {

struct RuntimeEnvironment {
    /**
     * The directory the command was invoked in. A project command loads its
     * project by passing this directory, or a path taken against it, to
     * scrap::Project::loadProject().
     */
    std::filesystem::path workingDirectory;

    /**
     * The directory the running scrap is in, or nothing when it is not known.
     */
    std::optional<std::filesystem::path> executableDirectory;

    /**
     * The directory scrap keeps what it installs in: SCRAP_HOME, else
     * ".scrap" below HOME, or nothing when neither is set.
     */
    std::optional<std::filesystem::path> scrapHome;

    /**
     * Where the system's own programs are found: the directories PATH lists,
     * in order, as given.
     */
    std::vector<std::filesystem::path> systemSearchPaths;

    /**
     * The compiler the environment asks for, from CXX, or empty when it says
     * nothing.
     */
    std::string preferredCompiler;

    /**
     * The C compiler the environment asks for, from CC, or empty when it says
     * nothing.
     */
    std::string preferredCCompiler;

    /**
     * The toolchain the environment chooses, system or a specifier as
     * written in SCRAP_TOOLCHAIN, or empty when it chooses none.
     */
    std::string requestedToolchain;

    /**
     * The URL of the toolchain index, from SCRAP_TOOLCHAIN_INDEX, or empty for
     * the official one.
     */
    std::string toolchainIndexUrl;

    /**
     * The file of root certificates to verify hosts against, from
     * SSL_CERT_FILE, or empty to look in the usual places.
     */
    std::string certificateFile;
    /**
     * The macOS SDK the environment names, from SDKROOT, or empty when it
     * names none.
     */
    std::string sdkRoot;
};

}  // namespace scrap::Command
