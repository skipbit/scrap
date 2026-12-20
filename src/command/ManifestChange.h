#pragma once

#include "project/Lockfile.h"
#include "project/ProjectLoader.h"

#include <expected>  // IWYU pragma: keep
#include <string>

namespace scrap::Command {

/**
 * @brief A change to scrap.toml and scrap.lock of a project, which both take
 *        or neither does.
 */
struct ManifestChange {
    std::string textBefore;  ///< What scrap.toml held when it was read.
    std::string text;
    Project::Lockfile lockfileBefore;  ///< What scrap.lock held when it was read.
    Project::Lockfile lockfile;
};

/**
 * @brief The text of scrap.toml of @p project, or the exit code (1) of the
 *        failure reported on standard error.
 */
[[nodiscard]] std::expected<std::string, int> readManifestText(const Project::LoadedProject& project);

/**
 * @brief Write @p change to scrap.toml and scrap.lock of @p project.
 *
 * A file that another command has changed since it was read is left as it is,
 * which is a failure. When scrap.lock cannot be written, scrap.toml gets back
 * what it held. A symbolic link stays one, and the file keeps its permissions.
 *
 * @return Nothing, or the exit code (1) of the failure reported on standard
 *         error.
 */
[[nodiscard]] std::expected<void, int> writeChange(const Project::LoadedProject& project, const ManifestChange& change);

}  // namespace scrap::Command
