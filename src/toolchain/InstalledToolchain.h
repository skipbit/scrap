#pragma once

#include "toolchain/HostEnvironment.h"
#include "toolchain/InstallRecord.h"
#include "toolchain/ToolchainArguments.h"
#include "toolchain/ToolchainSpecifier.h"
#include "toolchain/ToolchainVersion.h"

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

namespace scrap::Toolchain {

/**
 * @brief A toolchain installed below SCRAP_HOME for the host.
 */
struct InstalledToolchain {
    std::string family;
    ToolchainVersion version;
    std::filesystem::path directory;                               ///< <SCRAP_HOME>/toolchains/<family>/<version>/<platform>-<arch>
    std::filesystem::path compiler;                                ///< The C++ compiler inside the directory.
    std::optional<std::filesystem::path> cCompiler;                ///< The C compiler inside the directory, when the record names one.
    std::vector<std::filesystem::path> runtimeLibraryDirectories;  ///< Where its runtime libraries are inside the directory.
    ToolchainArguments arguments;                                  ///< What its compiler is given to compile and link with it.
    std::optional<std::string> ingotIntegrity = std::nullopt;      ///< The digest or SHA-256 the index gave for it, when the record holds one.

    /** The name that selects it, as <family>@<version>. */
    [[nodiscard]] std::string name() const;
};

/**
 * @brief Why an installed toolchain cannot build C.
 */
struct UnusableCCompiler {
    bool named;          ///< Whether the record names a C compiler, which is then not there or cannot be checked.
    std::string reason;  ///< What is wrong, naming the record.
    bool inaccessible;   ///< Whether looking at the C compiler was refused.
};

/**
 * @brief The C compiler of @p toolchain, for a build with C sources.
 *
 * It is looked at only then, so a toolchain whose record names none, or
 * names one that is not there, still builds C++ alone. A record written by
 * an earlier scrap names none, as does one installed from an index that
 * names none.
 *
 * @return The C compiler, or why the toolchain cannot build C.
 */
[[nodiscard]] std::expected<std::filesystem::path, UnusableCCompiler> usableCCompiler(const InstalledToolchain& toolchain);

/**
 * @brief No toolchain is built for the host scrap runs on.
 */
struct NoToolchainForHost { };

/**
 * @brief The installed toolchain that was found cannot be used.
 */
struct UnusableInstalled {
    std::string reason;  ///< What is wrong, naming the record.
    bool inaccessible;   ///< Whether looking at a path it needs was refused.
};

/**
 * @brief No toolchain the specifier names is installed.
 */
struct NotInstalled { };

/**
 * @brief The directory the versions of a family are kept in cannot be
 *        listed.
 */
struct CannotListToolchains {
    std::filesystem::path directory;
    std::error_code code;
};

/**
 * @brief Why no installed toolchain can be used for a specifier.
 */
using InstalledToolchainFault = std::variant<NoToolchainForHost, UnusableInstalled, NotInstalled, CannotListToolchains>;

/**
 * @brief The newest toolchain installed below @p scrapHome for @p host that
 *        @p specifier names.
 *
 * A toolchain counts as installed when its directory holds an install
 * record, or cannot be looked at to tell. A directory whose name is not a
 * version is passed over. When the newest one's record cannot be read, or
 * names a compiler that is not there, or a runtime library directory that is
 * not there, that is an error rather than a reason to choose an older one.
 *
 * @return The toolchain, nothing when none is installed, or why the one
 *         found cannot be used (UnusableInstalled) or the versions cannot
 *         be listed (CannotListToolchains).
 */
[[nodiscard]] std::expected<std::optional<InstalledToolchain>, InstalledToolchainFault> findInstalledToolchain(const std::filesystem::path& scrapHome,
                                                                                                               const HostEnvironment& host,
                                                                                                               const ToolchainSpecifier& specifier);

/**
 * @brief The newest toolchain installed below @p scrapHome for the host
 *        scrap runs on that @p specifier names.
 *
 * @return The toolchain, or why none can be used.
 */
[[nodiscard]] std::expected<InstalledToolchain, InstalledToolchainFault> findInstalledToolchainForHost(const std::filesystem::path& scrapHome,
                                                                                                       const ToolchainSpecifier& specifier);

/**
 * @brief One toolchain installed below @p scrapHome for @p host, to show as
 *        an example: the newest of the family that comes first by name.
 *
 * A family whose newest toolchain cannot be used, or is not one @p accepts,
 * is passed over.
 *
 * @return The toolchain, or nothing when none is installed.
 */
[[nodiscard]] std::optional<InstalledToolchain> anyInstalledToolchain(const std::filesystem::path& scrapHome,
                                                                      const HostEnvironment& host,
                                                                      const std::function<bool(const InstalledToolchain&)>& accepts);

/**
 * @brief The name of a toolchain installed for a host.
 */
struct InstalledName {
    std::string family;
    ToolchainVersion version;

    /** The name that selects it, as <family>@<version>. */
    [[nodiscard]] std::string text() const;
};

/**
 * @brief Every toolchain installed below @p scrapHome for @p host, by family
 *        and then from the oldest version.
 *
 * A toolchain counts as installed as for findInstalledToolchain(). Its
 * record is not read, so one that cannot be used is listed too.
 *
 * @return The names, or the directory that cannot be listed.
 */
[[nodiscard]] std::expected<std::vector<InstalledName>, CannotListToolchains> listInstalledToolchains(const std::filesystem::path& scrapHome,
                                                                                                      const HostEnvironment& host);

/**
 * @brief The name of the newest of @p installed that @p specifier names,
 *        as a build would use it, or nothing when it names none.
 */
[[nodiscard]] std::optional<std::string> newestNamedBy(const std::vector<InstalledName>& installed, const ToolchainSpecifier& specifier);

/**
 * @brief The names in @p installed that @p specifier names, in the order
 *        given.
 */
[[nodiscard]] std::vector<InstalledName> namedBy(const std::vector<InstalledName>& installed, const ToolchainSpecifier& specifier);

/**
 * @brief The install record in @p directory, when what it names is there.
 *
 * A record that cannot be looked up is one that cannot be used. So is one
 * written by an earlier scrap for a toolchain with libc++: it does not say
 * what the compiler needs to build with it.
 *
 * @return The record, nothing when @p directory holds none, or why the
 *         toolchain there cannot be used.
 */
[[nodiscard]] std::expected<std::optional<InstallRecord>, UnusableInstalled> usableInstallRecord(const std::filesystem::path& directory);

/**
 * @brief Why it cannot be told whether @p directory holds an install record,
 *        or nothing when it can.
 */
[[nodiscard]] std::optional<UnusableInstalled> whyRecordCannotBeChecked(const std::filesystem::path& directory);

}  // namespace scrap::Toolchain
