#include "toolchain/HostEnvironment.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace scrap::Toolchain {

namespace {

constexpr std::string_view LinuxPlatform = "linux";
constexpr std::string_view DarwinPlatform = "darwin";
constexpr std::string_view X8664Arch = "x86_64";
constexpr std::string_view Aarch64Arch = "aarch64";

std::optional<std::string_view> hostPlatform()
{
#if defined(__linux__)
    return LinuxPlatform;
#elif defined(__APPLE__)
    return DarwinPlatform;
#else
    return std::nullopt;
#endif
}

std::optional<std::string_view> hostArch()
{
#if defined(__x86_64__)
    return X8664Arch;
#elif defined(__aarch64__)
    return Aarch64Arch;
#else
    return std::nullopt;
#endif
}

}  // anonymous namespace

std::string HostEnvironment::directoryName() const
{
    std::string name{ platform };
    name += '-';
    name += arch;
    return name;
}

std::optional<HostEnvironment> hostEnvironment()
{
    const std::optional<std::string_view> platform = hostPlatform();
    const std::optional<std::string_view> arch = hostArch();
    if (! platform.has_value() || ! arch.has_value()) {
        return std::nullopt;
    }
    return HostEnvironment{ .platform = *platform, .arch = *arch };
}

std::span<const HostEnvironment> knownEnvironments()
{
    static constexpr std::array<HostEnvironment, 4> Environments{ {
        { .platform = LinuxPlatform, .arch = X8664Arch },
        { .platform = LinuxPlatform, .arch = Aarch64Arch },
        { .platform = DarwinPlatform, .arch = X8664Arch },
        { .platform = DarwinPlatform, .arch = Aarch64Arch },
    } };
    return Environments;
}

}  // namespace scrap::Toolchain
