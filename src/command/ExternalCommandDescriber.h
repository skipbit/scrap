#pragma once

#include <expected>
#include <filesystem>
#include <string>

namespace scrap::Command {

/**
 * @brief Asks an external command for the description help shows.
 */
class ExternalCommandDescriber {
public:
    virtual ~ExternalCommandDescriber();
    ExternalCommandDescriber(const ExternalCommandDescriber&) = default;
    ExternalCommandDescriber& operator=(const ExternalCommandDescriber&) = default;
    ExternalCommandDescriber(ExternalCommandDescriber&&) = default;
    ExternalCommandDescriber& operator=(ExternalCommandDescriber&&) = default;

    /**
     * @brief Ask @p executable to describe itself.
     *
     * @param executable Path to the scrap-* executable.
     * @return The description, or a message saying why there is none.
     */
    [[nodiscard]] virtual std::expected<std::string, std::string> describe(const std::filesystem::path& executable) = 0;

protected:
    ExternalCommandDescriber() = default;
};

}  // namespace scrap::Command
