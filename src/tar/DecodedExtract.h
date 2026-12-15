#pragma once

#include "tar/TarExtractor.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

namespace scrap::Tar {

/**
 * @brief The decoded data went past the size limit.
 */
struct DecodedTooLarge {
    std::uint64_t limit = 0;
};

/**
 * @brief What went wrong while extracting decoded data: the extraction, the
 *        decoding, or the size of what was decoded.
 */
template <typename DecodeError>
using DecodedExtractError = std::variant<ExtractError, DecodeError, DecodedTooLarge>;

/**
 * @brief Extracts into @p directory the tar data that @p decode produces, up to
 *        @p sizeLimit bytes of it.
 *
 * @p decode receives a consumer of decoded pieces and returns what went wrong
 * while decoding. An extraction failure, or data past @p sizeLimit, takes
 * precedence over the decoding failure it causes by stopping the decoder. The
 * piece that goes past @p sizeLimit is not extracted.
 *
 * @return Nothing when everything was decoded and extracted, or the first
 *         failure: creating the extractor, extracting, going past the limit,
 *         decoding, finishing.
 */
template <typename DecodeError, typename Decode>
[[nodiscard]] std::expected<void, DecodedExtractError<DecodeError>> extractDecoded(const std::filesystem::path& directory, const std::uint64_t sizeLimit, const Decode& decode)
{
    auto extractor = Extractor::into(directory);
    if (! extractor.has_value()) {
        return std::unexpected(DecodedExtractError<DecodeError>{ std::move(extractor.error()) });
    }
    std::optional<ExtractError> extractFailure;
    std::uint64_t decodedSize = 0;
    bool tooLarge = false;
    const auto decoded = decode(std::function<bool(std::string_view)>{ [&extractor, &extractFailure, &decodedSize, &tooLarge, sizeLimit](const std::string_view piece) {
        if (piece.size() > sizeLimit - decodedSize) {
            tooLarge = true;
            return false;
        }
        decodedSize += piece.size();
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
    if (tooLarge) {
        return std::unexpected(DecodedExtractError<DecodeError>{ DecodedTooLarge{ .limit = sizeLimit } });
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
