#include "file/MirrorTree.h"

#include "file/WholeFile.h"

#include <filesystem>
#include <system_error>
#include <vector>

namespace scrap::File {

namespace {

/**
 * The paths below @p root, relative to it, that are not directories.
 */
std::vector<std::filesystem::path> filesBelow(const std::filesystem::path& root, std::error_code& ec)
{
    std::vector<std::filesystem::path> files;
    if (! std::filesystem::exists(root, ec)) {
        return files;
    }
    for (auto entry = std::filesystem::recursive_directory_iterator{ root, ec }; ! ec && (entry != std::filesystem::recursive_directory_iterator{}); entry.increment(ec)) {
        if (entry->is_symlink() || ! entry->is_directory()) {
            files.push_back(entry->path().lexically_relative(root));
        }
    }
    return files;
}

/**
 * Whether @p first and @p second are the same link, or files of the same
 * bytes. One that cannot be read is like no other.
 */
bool alike(const std::filesystem::path& first, const std::filesystem::path& second)
{
    std::error_code ec;
    const bool link = std::filesystem::is_symlink(first, ec);
    if (link != std::filesystem::is_symlink(second, ec)) {
        return false;
    }
    if (link) {
        const std::filesystem::path target = std::filesystem::read_symlink(first, ec);
        return ! ec && (target == std::filesystem::read_symlink(second, ec)) && ! ec;
    }
    const auto size = std::filesystem::file_size(first, ec);
    if (ec || (size != std::filesystem::file_size(second, ec)) || ec) {
        return false;
    }
    const auto content = readWholeFile(first);
    return content.has_value() && (content == readWholeFile(second));
}

/**
 * Put the file or the link at @p from in place of anything at @p to.
 */
std::error_code replace(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::error_code ec;
    std::filesystem::remove_all(to, ec);
    if (! ec) {
        std::filesystem::create_directories(to.parent_path(), ec);
    }
    if (! ec) {
        std::filesystem::copy(from, to, std::filesystem::copy_options::copy_symlinks, ec);
    }
    return ec;
}

}  // anonymous namespace

std::error_code mirrorTree(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::error_code ec;
    const std::vector<std::filesystem::path> there = filesBelow(to, ec);
    if (ec) {
        return ec;
    }
    for (const std::filesystem::path& file : there) {
        const auto type = std::filesystem::symlink_status(from / file, ec).type();
        if ((type == std::filesystem::file_type::not_found) || (type == std::filesystem::file_type::directory)) {
            std::filesystem::remove(to / file, ec);
            if (ec) {
                return ec;
            }
        }
    }
    const std::vector<std::filesystem::path> wanted = filesBelow(from, ec);
    if (ec) {
        return ec;
    }
    for (const std::filesystem::path& file : wanted) {
        if (alike(from / file, to / file)) {
            continue;
        }
        if (const std::error_code replaced = replace(from / file, to / file); replaced) {
            return replaced;
        }
    }
    return {};
}

}  // namespace scrap::File
