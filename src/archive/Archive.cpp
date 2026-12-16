#include "archive/Archive.h"

#include "file/PosixFile.h"
#include "gz/GzFile.h"
#include "tar/DecodedExtract.h"
#include "tar/Descriptor.h"
#include "tar/TarErrorText.h"
#include "tar/TarExtractor.h"
#include "xz/XzFile.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <system_error>
#include <type_traits>
#include <unistd.h>
#include <variant>

namespace scrap::Archive {

namespace {

enum class Compression : std::uint8_t {
    Xz,
    Gzip,
    Unknown
};

constexpr std::array<std::uint8_t, 6> XzMagic{ 0xfd, 0x37, 0x7a, 0x58, 0x5a, 0x00 };
constexpr std::array<std::uint8_t, 2> GzipMagic{ 0x1f, 0x8b };

template <typename Alternative, typename... Candidates>
constexpr bool IsOneOf = (std::is_same_v<Alternative, Candidates> || ...);

bool beginsWith(const std::span<const std::uint8_t> head, const std::span<const std::uint8_t> magic)
{
    return head.size() >= magic.size() && std::equal(magic.begin(), magic.end(), head.begin());
}

ssize_t readHeadRetrying(const int descriptor, std::array<std::uint8_t, XzMagic.size()>& head)
{
    while (true) {
        const ssize_t received = ::pread(descriptor, head.data(), head.size(), 0);
        if (received >= 0 || errno != EINTR) {
            return received;
        }
    }
}

std::expected<Compression, NotUnpacked> compressionOf(const std::filesystem::path& file)
{
    const Tar::Descriptor descriptor{ ::open(file.c_str(), O_RDONLY | O_CLOEXEC) };
    if (descriptor.get() < 0) {
        const auto failure = File::lastFailure();
        return std::unexpected(NotUnpacked{ .reason = "cannot read the archive: " + failure.message(), .code = failure, .sizeLimit = std::nullopt });
    }
    std::array<std::uint8_t, XzMagic.size()> head{};
    const ssize_t received = readHeadRetrying(descriptor.get(), head);
    if (received < 0) {
        const auto failure = File::lastFailure();
        return std::unexpected(NotUnpacked{ .reason = "cannot read the archive: " + failure.message(), .code = failure, .sizeLimit = std::nullopt });
    }
    const std::span<const std::uint8_t> read{ head.data(), static_cast<std::size_t>(received) };
    if (beginsWith(read, XzMagic)) {
        return Compression::Xz;
    }
    if (beginsWith(read, GzipMagic)) {
        return Compression::Gzip;
    }
    return Compression::Unknown;
}

NotUnpacked unpackFailure(const Tar::ExtractError& error)
{
    return { .reason = Tar::describeExtractError(error), .code = Tar::systemFailureOf(error), .sizeLimit = std::nullopt };
}

template <typename DecodeError>
NotUnpacked unpackFailure(const DecodeError& error)
{
    return std::visit([]<typename Alternative>(const Alternative& alternative) -> NotUnpacked {
        if constexpr (IsOneOf<Alternative, Xz::CannotReadFile, Gz::CannotReadFile>) {
            return { .reason = "cannot read the archive: " + alternative.code.message(), .code = alternative.code, .sizeLimit = std::nullopt };
        } else if constexpr (IsOneOf<Alternative, Xz::NotAnXzFile, Gz::NotAGzipFile, Xz::CorruptData, Gz::CorruptData>) {
            return { .reason = "the archive is corrupt", .code = {}, .sizeLimit = std::nullopt };
        } else if constexpr (IsOneOf<Alternative, Xz::TruncatedData, Gz::TruncatedData>) {
            return { .reason = "the archive ends too soon", .code = {}, .sizeLimit = std::nullopt };
        } else if constexpr (IsOneOf<Alternative, Xz::OutOfMemory, Gz::OutOfMemory>) {
            return { .reason = "not enough memory to decode the archive", .code = std::make_error_code(std::errc::not_enough_memory), .sizeLimit = std::nullopt };
        } else {
            return { .reason = "decoding the archive stopped", .code = {}, .sizeLimit = std::nullopt };
        }
    }, error);
}

template <typename DecodeError>
using Decoder = std::function<std::expected<void, DecodeError>(const std::filesystem::path&, const std::function<bool(std::string_view)>&)>;

template <typename DecodeError>
std::expected<void, NotUnpacked> extract(const std::filesystem::path& file, const std::filesystem::path& directory, const std::uint64_t sizeLimit, const Decoder<DecodeError>& decode)
{
    const auto extracted = Tar::extractDecoded<DecodeError>(directory, sizeLimit, [&file, &decode](const auto& consume) {
        return decode(file, consume);
    });
    if (extracted.has_value()) {
        return {};
    }
    if (const auto* extractFailure = std::get_if<Tar::ExtractError>(&extracted.error())) {
        return std::unexpected(unpackFailure(*extractFailure));
    }
    if (const auto* tooLarge = std::get_if<Tar::DecodedTooLarge>(&extracted.error())) {
        return std::unexpected(NotUnpacked{ .reason = "the archive holds more than " + std::to_string(tooLarge->limit) + " bytes once unpacked", .code = {}, .sizeLimit = tooLarge->limit });
    }
    return std::unexpected(unpackFailure(std::get<DecodeError>(extracted.error())));
}

}  // anonymous namespace

std::expected<void, NotUnpacked> unpack(const std::filesystem::path& file, const std::filesystem::path& directory, const std::uint64_t sizeLimit)
{
    const auto compression = compressionOf(file);
    if (! compression.has_value()) {
        return std::unexpected(compression.error());
    }
    switch (*compression) {
    case Compression::Xz:
        return extract<Xz::DecodeError>(file, directory, sizeLimit, Xz::decodeFile);
    case Compression::Gzip:
        return extract<Gz::DecodeError>(file, directory, sizeLimit, Gz::decodeFile);
    case Compression::Unknown:
        break;
    }
    return std::unexpected(NotUnpacked{ .reason = "the archive is neither an xz nor a gzip file", .code = {}, .sizeLimit = std::nullopt });
}

}  // namespace scrap::Archive
