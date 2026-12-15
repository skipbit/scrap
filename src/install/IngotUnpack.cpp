#include "install/IngotUnpack.h"

#include "tar/DecodedExtract.h"
#include "tar/TarErrorText.h"
#include "tar/TarExtractor.h"
#include "xz/XzFile.h"

#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <string>
#include <system_error>
#include <type_traits>
#include <variant>

namespace scrap::Install {

namespace {

IngotNotUnpacked unpackFailure(const Tar::ExtractError& error)
{
    return { .reason = Tar::describeExtractError(error), .code = Tar::systemFailureOf(error) };
}

IngotNotUnpacked unpackFailure(const Xz::DecodeError& error)
{
    return std::visit([]<typename Alternative>(const Alternative& alternative) -> IngotNotUnpacked {
        if constexpr (std::is_same_v<Alternative, Xz::CannotReadFile>) {
            return { .reason = "cannot read the ingot: " + alternative.code.message(), .code = alternative.code };
        } else if constexpr (std::is_same_v<Alternative, Xz::NotAnXzFile>) {
            return { .reason = "the ingot is not an xz file", .code = {} };
        } else if constexpr (std::is_same_v<Alternative, Xz::CorruptData>) {
            return { .reason = "the ingot is corrupt", .code = {} };
        } else if constexpr (std::is_same_v<Alternative, Xz::TruncatedData>) {
            return { .reason = "the ingot ends too soon", .code = {} };
        } else if constexpr (std::is_same_v<Alternative, Xz::OutOfMemory>) {
            return { .reason = "not enough memory to decode the ingot", .code = std::make_error_code(std::errc::not_enough_memory) };
        } else {
            return { .reason = "decoding the ingot stopped", .code = {} };
        }
    }, error);
}

}  // anonymous namespace

std::expected<void, IngotNotUnpacked> unpack(const std::filesystem::path& ingot, const std::filesystem::path& directory, const std::uint64_t sizeLimit)
{
    const auto extracted = Tar::extractDecoded<Xz::DecodeError>(directory, sizeLimit, [&ingot](const auto& consume) {
        return Xz::decodeFile(ingot, consume);
    });
    if (extracted.has_value()) {
        return {};
    }
    if (const auto* extractFailure = std::get_if<Tar::ExtractError>(&extracted.error())) {
        return std::unexpected(unpackFailure(*extractFailure));
    }
    if (const auto* tooLarge = std::get_if<Tar::DecodedTooLarge>(&extracted.error())) {
        return std::unexpected(IngotNotUnpacked{ .reason = "the ingot holds more than " + std::to_string(tooLarge->limit) + " bytes once unpacked", .code = {} });
    }
    return std::unexpected(unpackFailure(std::get<Xz::DecodeError>(extracted.error())));
}

}  // namespace scrap::Install
