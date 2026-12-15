#pragma once

#include "tar/TarExtractor.h"

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

namespace scrap::Tar {

/**
 * @brief What went wrong while extracting decoded data: the extraction or the
 *        decoding.
 */
template <typename DecodeError>
using DecodedExtractError = std::variant<ExtractError, DecodeError>;

/**
 * @brief Extracts into @p directory the tar data that @p decode produces.
 *
 * @p decode receives a consumer of decoded pieces and returns what went wrong
 * while decoding. An extraction failure takes precedence over the decoding
 * failure it causes by stopping the decoder.
 *
 * @return Nothing when everything was decoded and extracted, or the first
 *         failure: creating the extractor, extracting, decoding, finishing.
 */
template <typename DecodeError, typename Decode>
[[nodiscard]] std::expected<void, DecodedExtractError<DecodeError>> extractDecoded(const std::filesystem::path& directory, const Decode& decode)
{
    auto extractor = Extractor::into(directory);
    if (! extractor.has_value()) {
        return std::unexpected(DecodedExtractError<DecodeError>{ std::move(extractor.error()) });
    }
    std::optional<ExtractError> extractFailure;
    const auto decoded = decode(std::function<bool(std::string_view)>{ [&extractor, &extractFailure](const std::string_view piece) {
        auto fed = extractor->feed(piece);
        if (! fed.has_value()) {
            extractFailure = std::move(fed.error());
            return false;
        }
        return true;
    } });
    if (extractFailure.has_value()) {
        return std::unexpected(DecodedExtractError<DecodeError>{ std::move(*extractFailure) });
    }
    if (! decoded.has_value()) {
        return std::unexpected(DecodedExtractError<DecodeError>{ decoded.error() });
    }
    if (auto finished = extractor->finish(); ! finished.has_value()) {
        return std::unexpected(DecodedExtractError<DecodeError>{ std::move(finished.error()) });
    }
    return {};
}

}  // namespace scrap::Tar
