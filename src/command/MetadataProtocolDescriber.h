#pragma once

#include "command/ExternalCommandDescriber.h"

#include <chrono>
#include <expected>
#include <filesystem>
#include <string>

namespace scrap::Command {

/**
 * @brief Asks an external command for its description via the
 * `--scrap-metadata` protocol, falling back to `--help`.
 *
 * The executable is started without a shell, at its canonicalized path, with
 * the one flag as its only argument. Only the first non-empty line of stdout
 * is used, as plain text.
 */
class MetadataProtocolDescriber final : public ExternalCommandDescriber {
public:
    /**
     * @brief Construct with an optional subprocess timeout.
     *
     * @param timeout Maximum time to wait for a probe subprocess before it
     *   is killed and treated as a failed attempt. Exposed so tests can pass
     *   a short value and keep runtime bounded.
     */
    explicit MetadataProtocolDescriber(std::chrono::milliseconds timeout = DefaultTimeout);

    /**
     * @brief Ask by running `<executable> --scrap-metadata`,
     * falling back to `<executable> --help` if that attempt fails.
     *
     * @param executable Path to the scrap-* executable.
     * @return The description, or a message saying why neither flag gave one.
     */
    [[nodiscard]] std::expected<std::string, std::string> describe(const std::filesystem::path& executable) override;

private:
    static constexpr std::chrono::milliseconds DefaultTimeout{ 2000 };

    std::chrono::milliseconds _timeout;
};

}  // namespace scrap::Command
