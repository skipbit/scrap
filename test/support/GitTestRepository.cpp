#include "support/GitTestRepository.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::TestSupport {

std::vector<std::filesystem::path> directoriesOfPath()
{
    std::vector<std::filesystem::path> directories;
    const char* path = std::getenv("PATH");
    std::istringstream stream{ path == nullptr ? "" : path };
    for (std::string directory; std::getline(stream, directory, ':');) {
        directories.emplace_back(directory);
    }
    return directories;
}

GitTestSettings::GitTestSettings(const std::filesystem::path& home)
    : _home("HOME", home.string())
    , _global("GIT_CONFIG_GLOBAL", (home / ".gitconfig").string())
    , _noSystem("GIT_CONFIG_NOSYSTEM", "1")
{
}

GitTestRepository::GitTestRepository(std::filesystem::path directory, const std::string_view objectFormat)
    : _directory(std::move(directory))
{
    std::filesystem::create_directories(_directory);
    git("init -q --object-format=" + std::string{ objectFormat });
    git("symbolic-ref HEAD refs/heads/main");
}

std::string GitTestRepository::url() const
{
    return "file://" + _directory.string();
}

std::string GitTestRepository::git(const std::string_view arguments) const
{
    const std::string command = "git -C '" + _directory.string() + "' -c user.name=Test -c user.email=test@example.org " + std::string{ arguments };
    std::FILE* pipe = ::popen(command.c_str(), "r");
    if (pipe == nullptr) {
        ADD_FAILURE() << "cannot run " << command;
        return {};
    }
    std::string output;
    std::array<char, 4096> buffer{};
    for (std::size_t count = 0; (count = std::fread(buffer.data(), 1, buffer.size(), pipe)) > 0;) {
        output.append(buffer.data(), count);
    }
    EXPECT_EQ(::pclose(pipe), 0) << command;
    if (output.ends_with('\n')) {
        output.pop_back();
    }
    return output;
}

void GitTestRepository::write(const std::string_view relative, const std::string_view content) const
{
    const std::filesystem::path file = _directory / relative;
    std::filesystem::create_directories(file.parent_path());
    std::ofstream stream(file, std::ios::binary);
    stream << content;
    stream.close();
    EXPECT_TRUE(stream.good()) << file;
}

std::string GitTestRepository::commit() const
{
    git("add --all");
    git("commit -q --allow-empty -m change");
    return git("rev-parse HEAD");
}

}  // namespace scrap::TestSupport
