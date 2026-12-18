#include "git/Submodules.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scrap::Git {

namespace {

/**
 * Take the text before the next @p separator off the front of @p rest, and
 * the separator with it.
 */
std::string_view takeUntil(std::string_view& rest, const char separator)
{
    const std::string_view taken = rest.substr(0, rest.find(separator));
    rest.remove_prefix(taken.size() < rest.size() ? taken.size() + 1 : taken.size());
    return taken;
}

/**
 * Take the last directory off @p url, as git does it, and return what parted
 * it from the rest.
 */
char removeLastDirectory(std::string& url)
{
    for (const char separator : { '/', ':' }) {
        if (const std::size_t position = url.rfind(separator); position != std::string::npos) {
            url.resize(position);
            return separator;
        }
    }
    url = ".";
    return '/';
}

}  // anonymous namespace

std::vector<Submodule> submodulesIn(const std::string_view tree)
{
    // Each entry is "<mode> <type> <id>\t<path>", and one of another
    // repository has the type "commit".
    std::vector<Submodule> submodules;
    for (std::string_view rest = tree; ! rest.empty();) {
        std::string_view entry = takeUntil(rest, '\0');
        takeUntil(entry, ' ');
        const std::string_view type = takeUntil(entry, ' ');
        const std::string_view id = takeUntil(entry, '\t');
        if (type == "commit") {
            submodules.push_back({ .path = std::string{ entry }, .commit = std::string{ id } });
        }
    }
    return submodules;
}

std::vector<SubmoduleSettings> submoduleSettingsIn(const std::string_view entries)
{
    // Each entry is "submodule.<name>.<setting>\n<value>", and the name may
    // have dots of its own.
    std::map<std::string, SubmoduleSettings, std::less<>> byName;
    for (std::string_view rest = entries; ! rest.empty();) {
        std::string_view value = takeUntil(rest, '\0');
        const std::string_view key = takeUntil(value, '\n');
        if (! key.starts_with("submodule.")) {
            continue;
        }
        const std::size_t dot = key.rfind('.');
        SubmoduleSettings& settings = byName[std::string{ key.substr(0, dot) }];
        const std::string_view setting = key.substr(dot + 1);
        if (setting == "path") {
            settings.path = value;
        } else if (setting == "url") {
            settings.url = value;
        } else if (setting == "update") {
            settings.update = value;
        }
    }
    std::vector<SubmoduleSettings> all;
    all.reserve(byName.size());
    for (auto& [name, settings] : byName) {
        all.push_back(std::move(settings));
    }
    return all;
}

std::string submoduleUrl(const std::string& parent, const std::string& url)
{
    std::string_view rest = url;
    if (! rest.starts_with("./") && ! rest.starts_with("../")) {
        return url;
    }
    std::string base = parent;
    if (base.ends_with('/')) {
        base.pop_back();
    }
    char separator = '/';
    while (true) {
        if (rest.starts_with("../")) {
            rest.remove_prefix(3);
            if (removeLastDirectory(base) == ':') {
                separator = ':';
            }
        } else if (rest.starts_with("./")) {
            rest.remove_prefix(2);
        } else {
            break;
        }
    }
    if (rest.ends_with('/')) {
        rest.remove_suffix(1);
    }
    return base + separator + std::string{ rest };
}

std::error_code checkSubmodulePlace(const std::filesystem::path& root, const std::filesystem::path& path)
{
    std::error_code ec;
    std::filesystem::path place = root;
    for (const std::filesystem::path& component : path) {
        place /= component;
        const std::filesystem::file_status status = std::filesystem::symlink_status(place, ec);
        if (ec) {
            return ec;
        }
        if (! std::filesystem::is_directory(status)) {
            return std::make_error_code(std::errc::not_a_directory);
        }
    }
    const bool empty = std::filesystem::is_empty(place, ec);
    if (! ec && ! empty) {
        return std::make_error_code(std::errc::directory_not_empty);
    }
    return ec;
}

}  // namespace scrap::Git
