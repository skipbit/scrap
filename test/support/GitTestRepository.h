#pragma once

#include "support/ScopedVariable.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::TestSupport {

/**
 * @brief The directories PATH names, where the git command is found.
 */
[[nodiscard]] std::vector<std::filesystem::path> directoriesOfPath();

/**
 * @brief Has git read no settings but those in one file while it lives.
 */
class GitTestSettings {
public:
    /**
     * @param home A directory that stands for the user's home, where the
     *        settings are kept in .gitconfig.
     */
    explicit GitTestSettings(const std::filesystem::path& home);

private:
    ScopedVariable _home;
    ScopedVariable _global;
    ScopedVariable _noSystem;
};

/**
 * @brief A git repository on disk, made when constructed.
 *
 * A git command that fails is reported as a test failure.
 */
class GitTestRepository {
public:
    /**
     * @param directory Where the repository is made.
     * @param objectFormat "sha1" or "sha256".
     */
    explicit GitTestRepository(std::filesystem::path directory, std::string_view objectFormat = "sha1");

    /**
     * @brief The URL git fetches the repository from.
     */
    [[nodiscard]] std::string url() const;

    /**
     * @brief Run git with @p arguments, as a shell reads them, in the
     *        repository, and return what it wrote without the last newline.
     */
    std::string git(std::string_view arguments) const;

    /**
     * @brief Write a file with @p content in the working tree.
     */
    void write(std::string_view relative, std::string_view content) const;

    /**
     * @brief Commit the whole working tree, and return the id of the commit.
     */
    std::string commit() const;

private:
    std::filesystem::path _directory;
};

}  // namespace scrap::TestSupport
