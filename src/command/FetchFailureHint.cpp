#include "command/FetchFailureHint.h"

#include "command/WriteFailureHint.h"
#include "fetch/UrlFetch.h"

#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace scrap::Command {

namespace {

constexpr std::string_view NetworkHint = "hint: check the network connection and run the command again\n";
constexpr std::string_view CertificateHint = "hint: install the root certificates of the system, such as the ca-certificates package, or set SSL_CERT_FILE to a file holding them\n";
constexpr std::string_view OneFileSystemHint = "hint: keep everything below the toolchains directory on one file system\n";

std::string hintFor([[maybe_unused]] const Fetch::UrlRefused& error)
{
    return std::string{ RetryHint };
}

std::string hintFor([[maybe_unused]] const Fetch::NoCertificateBundle& error)
{
    return std::string{ CertificateHint };
}

std::string hintFor([[maybe_unused]] const Fetch::CertificateFailure& error)
{
    return std::string{ CertificateHint };
}

std::string hintFor([[maybe_unused]] const Fetch::TransferFailure& error)
{
    return std::string{ NetworkHint };
}

std::string hintFor([[maybe_unused]] const Fetch::UnexpectedStatus& error)
{
    return std::string{ NetworkHint };
}

std::string hintFor([[maybe_unused]] const Fetch::TooManyRedirects& error)
{
    return std::string{ NetworkHint };
}

std::string hintFor([[maybe_unused]] const Fetch::ContentTooLarge& error)
{
    return std::string{ RetryHint };
}

std::string hintFor(const Fetch::CannotWriteDestination& error)
{
    return hintForWriteFailure(error.code);
}

}  // anonymous namespace

std::string hintForWriteFailure(const std::error_code& code)
{
    if (code == std::errc::cross_device_link) {
        return std::string{ OneFileSystemHint };
    }
    return std::string{ sharedWriteHint(code).value_or(RetryHint) };
}

std::string hintForFetchError(const Fetch::FetchError& error)
{
    return std::visit([](const auto& alternative) -> std::string {
        return hintFor(alternative);
    }, error);
}

}  // namespace scrap::Command
