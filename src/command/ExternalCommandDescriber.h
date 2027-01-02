#pragma once

#include <filesystem>
#include <optional>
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
     * May be called on several threads at the same time.
     *
     * @param executable Path to the scrap-* executable.
     * @return The description, or nothing when the command gives none.
     */
    [[nodiscard]] virtual std::optional<std::string> describe(const std::filesystem::path& executable) = 0;

protected:
    ExternalCommandDescriber() = default;
};

}  // namespace scrap::Command
