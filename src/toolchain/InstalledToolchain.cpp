#include "toolchain/InstalledToolchain.h"

#include "file/WholeFile.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/InstallRecord.h"
#include "toolchain/RuntimeLibraryName.h"
#include "toolchain/ScrapHomeLayout.h"
#include "toolchain/ToolchainName.h"
#include "toolchain/ToolchainSpecifier.h"
#include "toolchain/ToolchainVersion.h"

#include <algorithm>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <functional>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Toolchain {

namespace {

/**
 * Whether @p ec tells that this user is not let in.
 */
bool isRefusal(const std::error_code& ec)
{
    return (ec == std::errc::permission_denied) || (ec == std::errc::operation_not_permitted);
}

/**
 * Whether @p directory holds an install record, or why that cannot be told.
 */
std::expected<bool, UnusableInstalled> holdsInstallRecord(const std::filesystem::path& directory)
{
    const std::filesystem::path recordFile = directory / InstallRecordName;
    std::error_code ec;
    const auto status = std::filesystem::status(recordFile, ec);
    if (! std::filesystem::status_known(status)) {
        return std::unexpected(UnusableInstalled{ .reason = "'" + recordFile.string() + "' cannot be checked: " + ec.message(), .inaccessible = isRefusal(ec) });
    }
    return status.type() != std::filesystem::file_type::not_found;
}

/**
 * Whether @p directory holds a toolchain installed to the end, or cannot be
 * looked at and so may hold one.
 */
bool mayBeInstalled(const std::filesystem::path& directory)
{
    return holdsInstallRecord(directory).value_or(true);
}

/**
 * The install record that @p directory holds.
 */
std::expected<InstallRecord, UnusableInstalled> readRecordFile(const std::filesystem::path& directory)
{
    const std::filesystem::path recordFile = directory / InstallRecordName;
    const auto text = File::readWholeFile(recordFile);
    if (! text.has_value()) {
        if (auto unchecked = whyRecordCannotBeChecked(directory); unchecked.has_value()) {
            return std::unexpected(std::move(*unchecked));
        }
        // A regular file that cannot be opened is taken as one refused to this user.
        std::error_code ec;
        const bool refused = (text.error() == File::ReadFailure::CannotOpen) && std::filesystem::is_regular_file(recordFile, ec);
        return std::unexpected(UnusableInstalled{ .reason = "cannot read '" + recordFile.string() + "'", .inaccessible = refused });
    }
    auto record = parseInstallRecord(*text);
    if (! record.has_value()) {
        return std::unexpected(UnusableInstalled{ .reason = "'" + recordFile.string() + "': " + record.error(), .inaccessible = false });
    }
    return std::move(*record);
}

/**
 * How a reason names @p named, which @p recordFile names as the @p what,
 * up to what is wrong with it.
 */
std::string namingOf(const std::filesystem::path& recordFile, std::string_view what, const std::filesystem::path& named)
{
    return "'" + recordFile.string() + "' names the " + std::string{ what } + " '" + named.string() + "', which ";
}

/**
 * Why @p named, which @p recordFile names as the @p what, cannot be used
 * when looking at it failed with @p ec.
 */
UnusableInstalled uncheckedPathFault(const std::filesystem::path& recordFile, std::string_view what, const std::filesystem::path& named, const std::error_code& ec)
{
    return UnusableInstalled{ .reason = namingOf(recordFile, what, named) + "cannot be checked: " + ec.message(), .inaccessible = isRefusal(ec) };
}

/**
 * Why @p named, which @p recordFile names as the @p what, cannot be used,
 * given the @p status that looking at it gave and the error @p ec it set.
 */
UnusableInstalled namedPathFault(const std::filesystem::path& recordFile,
                                 std::string_view what,
                                 const std::filesystem::path& named,
                                 const std::filesystem::file_status& status,
                                 const std::error_code& ec)
{
    if (! std::filesystem::status_known(status)) {
        return uncheckedPathFault(recordFile, what, named, ec);
    }
    return UnusableInstalled{ .reason = namingOf(recordFile, what, named) + "is not there", .inaccessible = false };
}

/**
 * Whether what @p record names is there in @p directory.
 *
 * @return Nothing when it is, or what is missing or cannot be checked.
 */
std::expected<void, UnusableInstalled> checkRecordedPaths(const std::filesystem::path& directory, const InstallRecord& record)
{
    const std::filesystem::path recordFile = directory / InstallRecordName;
    const std::filesystem::path compiler = directory / record.compiler;
    std::error_code ec;
    if (const auto status = std::filesystem::status(compiler, ec); ! std::filesystem::exists(status)) {
        return std::unexpected(namedPathFault(recordFile, "compiler", compiler, status, ec));
    }
    for (const std::filesystem::path& recorded : record.runtimeLibraryDirectories) {
        const std::filesystem::path runtimeLibraryDirectory = directory / recorded;
        if (const auto status = std::filesystem::status(runtimeLibraryDirectory, ec); ! std::filesystem::is_directory(status)) {
            return std::unexpected(namedPathFault(recordFile, "runtime library directory", runtimeLibraryDirectory, status, ec));
        }
    }
    return {};
}

/**
 * Why the record in @p directory cannot be used as it is: one written by an
 * earlier scrap names a runtime library directory that holds libc++, and
 * says nothing of what the compiler needs to build with it.
 */
std::expected<void, UnusableInstalled> checkRecordedArguments(const std::filesystem::path& directory, const InstallRecord& record)
{
    if ((! record.arguments.compile.empty()) || (! record.arguments.link.empty())) {
        return {};
    }
    for (const std::filesystem::path& recorded : record.runtimeLibraryDirectories) {
        const std::filesystem::path runtimeLibraryDirectory = directory / recorded;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(runtimeLibraryDirectory, ec), end; (! ec) && (it != end); it.increment(ec)) {
            if (isLibcxxName(it->path().filename().string())) {
                return std::unexpected(UnusableInstalled{ .reason = "'" + (directory / InstallRecordName).string()
                                                                    + "' was written by an earlier scrap, which did not record how to build with the libc++ in '"
                                                                    + runtimeLibraryDirectory.string() + "'",
                                                          .inaccessible = false });
            }
        }
        if (ec) {
            return std::unexpected(uncheckedPathFault(directory / InstallRecordName, "runtime library directory", runtimeLibraryDirectory, ec));
        }
    }
    return {};
}

/**
 * The record in @p directory, when what it names is there and says how to
 * build with it.
 */
std::expected<InstallRecord, UnusableInstalled> readUsableRecord(const std::filesystem::path& directory)
{
    auto record = readRecordFile(directory);
    if (! record.has_value()) {
        return record;
    }
    if (auto checked = checkRecordedPaths(directory, *record); ! checked.has_value()) {
        return std::unexpected(std::move(checked.error()));
    }
    if (auto checked = checkRecordedArguments(directory, *record); ! checked.has_value()) {
        return std::unexpected(std::move(checked.error()));
    }
    return record;
}

/**
 * The installed toolchain in @p directory, read from its install record.
 */
std::expected<InstalledToolchain, UnusableInstalled> readInstalled(const std::string& family, const ToolchainVersion& version, const std::filesystem::path& directory)
{
    const auto record = readUsableRecord(directory);
    if (! record.has_value()) {
        return std::unexpected(record.error());
    }
    std::vector<std::filesystem::path> runtimeLibraryDirectories;
    for (const std::filesystem::path& recorded : record->runtimeLibraryDirectories) {
        runtimeLibraryDirectories.push_back(directory / recorded);
    }
    std::optional<std::filesystem::path> cCompiler = record->cCompiler.transform([&directory](const std::filesystem::path& recorded) {
        return directory / recorded;
    });
    return InstalledToolchain{ .family = family,
                               .version = version,
                               .directory = directory,
                               .compiler = directory / record->compiler,
                               .cCompiler = std::move(cCompiler),
                               .runtimeLibraryDirectories = std::move(runtimeLibraryDirectories),
                               .arguments = record->arguments,
                               .ingotIntegrity = record->ingotIntegrity };
}

/**
 * A version of a family installed for a host, and the directory it is in.
 */
struct InstalledVersion {
    ToolchainVersion version;
    std::filesystem::path directory;
};

/**
 * The versions of @p family installed below @p scrapHome for @p host, in no
 * particular order. A family that is not there has none.
 */
std::expected<std::vector<InstalledVersion>, CannotListToolchains> installedVersions(const std::filesystem::path& scrapHome,
                                                                                     const HostEnvironment& host,
                                                                                     const std::string& family)
{
    const std::filesystem::path familyPath = familyDirectory(scrapHome, family);
    std::error_code ec;
    std::filesystem::directory_iterator entries(familyPath, ec);
    if (ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory) {
        return std::vector<InstalledVersion>{};
    }
    if (ec) {
        return std::unexpected(CannotListToolchains{ .directory = familyPath, .code = ec });
    }

    std::vector<InstalledVersion> versions;
    // The failure is read straight after the step that caused it, since an
    // increment that fails leaves the iterator at the end.
    for (const std::filesystem::directory_iterator end; entries != end;) {
        std::optional<ToolchainVersion> version = ToolchainVersion::parse(entries->path().filename().string());
        std::filesystem::path directory = entries->path() / host.directoryName();
        if (version.has_value() && mayBeInstalled(directory)) {
            versions.push_back(InstalledVersion{ .version = std::move(*version), .directory = std::move(directory) });
        }
        entries.increment(ec);
        if (ec) {
            return std::unexpected(CannotListToolchains{ .directory = familyPath, .code = ec });
        }
    }
    return versions;
}

/**
 * The families of toolchains installed below @p scrapHome, sorted. None
 * are there when the toolchains directory is not.
 */
std::expected<std::vector<std::string>, CannotListToolchains> installedFamilies(const std::filesystem::path& scrapHome)
{
    const std::filesystem::path directory = toolchainsDirectory(scrapHome);
    std::vector<std::string> families;
    std::error_code ec;
    std::filesystem::directory_iterator entries(directory, ec);
    if (ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory) {
        return families;
    }
    for (const std::filesystem::directory_iterator end; (! ec) && (entries != end); entries.increment(ec)) {
        std::string name = entries->path().filename().string();
        if (isToolchainName(name)) {
            families.push_back(std::move(name));
        }
    }
    if (ec) {
        return std::unexpected(CannotListToolchains{ .directory = directory, .code = ec });
    }
    std::ranges::sort(families);
    return families;
}

/**
 * The newest of @p installed that @p specifier names, nothing when it names
 * none. @p familyOf and @p versionOf read the family and the version of an
 * element.
 */
template <typename Range, typename FamilyOf, typename VersionOf>
const std::ranges::range_value_t<Range>* newestMatching(const Range& installed, const ToolchainSpecifier& specifier, FamilyOf familyOf, VersionOf versionOf)
{
    const std::ranges::range_value_t<Range>* newest = nullptr;
    for (const auto& each : installed) {
        if (specifier.matches(std::invoke(familyOf, each), std::invoke(versionOf, each)) && ((newest == nullptr) || (std::invoke(versionOf, each) > std::invoke(versionOf, *newest)))) {
            newest = &each;
        }
    }
    return newest;
}

}  // anonymous namespace

std::optional<UnusableInstalled> whyRecordCannotBeChecked(const std::filesystem::path& directory)
{
    const auto held = holdsInstallRecord(directory);
    if (held.has_value()) {
        return std::nullopt;
    }
    return held.error();
}

std::expected<std::optional<InstallRecord>, UnusableInstalled> usableInstallRecord(const std::filesystem::path& directory)
{
    if (! mayBeInstalled(directory)) {
        return std::nullopt;
    }
    auto record = readUsableRecord(directory);
    if (! record.has_value()) {
        return std::unexpected(std::move(record.error()));
    }
    return std::move(*record);
}

std::string InstalledToolchain::name() const
{
    return family + "@" + version.text();
}

std::expected<std::filesystem::path, UnusableCCompiler> usableCCompiler(const InstalledToolchain& toolchain)
{
    const std::filesystem::path recordFile = toolchain.directory / InstallRecordName;
    if (! toolchain.cCompiler.has_value()) {
        return std::unexpected(UnusableCCompiler{ .named = false, .reason = "'" + recordFile.string() + "' names no C compiler", .inaccessible = false });
    }
    std::error_code ec;
    if (const auto status = std::filesystem::status(*toolchain.cCompiler, ec); ! std::filesystem::exists(status)) {
        UnusableInstalled fault = namedPathFault(recordFile, "C compiler", *toolchain.cCompiler, status, ec);
        return std::unexpected(UnusableCCompiler{ .named = true, .reason = std::move(fault.reason), .inaccessible = fault.inaccessible });
    }
    return *toolchain.cCompiler;
}

std::expected<std::optional<InstalledToolchain>, InstalledToolchainFault> findInstalledToolchain(const std::filesystem::path& scrapHome,
                                                                                                 const HostEnvironment& host,
                                                                                                 const ToolchainSpecifier& specifier)
{
    const auto versions = installedVersions(scrapHome, host, specifier.family);
    if (! versions.has_value()) {
        return std::unexpected(versions.error());
    }
    const InstalledVersion* newest = newestMatching(*versions, specifier, [&specifier](const InstalledVersion&) -> const std::string& {
        return specifier.family;
    }, &InstalledVersion::version);
    if (newest == nullptr) {
        return std::nullopt;
    }
    auto installed = readInstalled(specifier.family, newest->version, newest->directory);
    if (! installed.has_value()) {
        return std::unexpected(std::move(installed.error()));
    }
    return std::move(*installed);
}

std::expected<InstalledToolchain, InstalledToolchainFault> findInstalledToolchainForHost(const std::filesystem::path& scrapHome,
                                                                                         const ToolchainSpecifier& specifier)
{
    const auto host = hostEnvironment();
    if (! host.has_value()) {
        return std::unexpected(NoToolchainForHost{});
    }
    auto found = findInstalledToolchain(scrapHome, *host, specifier);
    if (! found.has_value()) {
        return std::unexpected(std::move(found.error()));
    }
    std::optional<InstalledToolchain>& toolchain = *found;
    if (! toolchain.has_value()) {
        return std::unexpected(NotInstalled{});
    }
    return std::move(*toolchain);
}

std::optional<InstalledToolchain> anyInstalledToolchain(const std::filesystem::path& scrapHome,
                                                        const HostEnvironment& host,
                                                        const std::function<bool(const InstalledToolchain&)>& accepts)
{
    const auto families = installedFamilies(scrapHome);
    if (! families.has_value()) {
        return std::nullopt;
    }
    for (const std::string& family : *families) {
        const auto found = findInstalledToolchain(scrapHome, host, ToolchainSpecifier{ .family = family, .version = std::nullopt });
        if (! found.has_value()) {
            continue;
        }
        const std::optional<InstalledToolchain>& toolchain = *found;
        if (toolchain.has_value() && accepts(*toolchain)) {
            return toolchain;
        }
    }
    return std::nullopt;
}

std::optional<std::string> newestNamedBy(const std::vector<InstalledName>& installed, const ToolchainSpecifier& specifier)
{
    const InstalledName* newest = newestMatching(installed, specifier, &InstalledName::family, &InstalledName::version);
    if (newest == nullptr) {
        return std::nullopt;
    }
    return newest->text();
}

std::vector<InstalledName> namedBy(const std::vector<InstalledName>& installed, const ToolchainSpecifier& specifier)
{
    std::vector<InstalledName> named;
    for (const InstalledName& each : installed) {
        if (specifier.matches(each.family, each.version)) {
            named.push_back(each);
        }
    }
    return named;
}

std::string InstalledName::text() const
{
    return family + "@" + version.text();
}

std::expected<std::vector<InstalledName>, CannotListToolchains> listInstalledToolchains(const std::filesystem::path& scrapHome, const HostEnvironment& host)
{
    auto families = installedFamilies(scrapHome);
    if (! families.has_value()) {
        return std::unexpected(std::move(families.error()));
    }
    std::vector<InstalledName> names;
    for (const std::string& family : *families) {
        auto versions = installedVersions(scrapHome, host, family);
        if (! versions.has_value()) {
            return std::unexpected(std::move(versions.error()));
        }
        std::ranges::sort(*versions, {}, &InstalledVersion::version);
        for (InstalledVersion& installed : *versions) {
            names.push_back(InstalledName{ .family = family, .version = std::move(installed.version) });
        }
    }
    return names;
}

}  // namespace scrap::Toolchain
