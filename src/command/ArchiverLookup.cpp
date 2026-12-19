#include "command/ArchiverLookup.h"

#include "command/ProjectDiagnostic.h"
#include "toolchain/SystemArchiver.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iostream>
#include <utility>
#include <vector>

namespace scrap::Command {

std::expected<std::filesystem::path, int> lookUpArchiver(const std::filesystem::path& compiler, const std::vector<std::filesystem::path>& searchPaths)
{
    auto archiver = Toolchain::findArchiver(compiler, searchPaths);
    if (! archiver.has_value()) {
        const auto& named = archiver.error().named;
        std::cerr << (named.has_value() ? renderArchiverNotFound(*named, compiler) : renderArchiverNotNamed(compiler));
        return std::unexpected(1);
    }
    return std::move(*archiver);
}

}  // namespace scrap::Command
