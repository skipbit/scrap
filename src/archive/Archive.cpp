#include "archive/Archive.h"

#include "file/PosixFile.h"
#include "gz/GzFile.h"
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
#include <string_view>
#include <sys/types.h>
#include <system_error>
#include <type_traits>
#include <unistd.h>
#include <utility>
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
        return std::unexpected(NotUnpacked{ .reason = "cannot read the archive: " + failure.message(), .code = failure });
    }
    std::array<std::uint8_t, XzMagic.size()> head{};
    const ssize_t received = readHeadRetrying(descriptor.get(), head);
    if (received < 0) {
        const auto failure = File::lastFailure();
        return std::unexpected(NotUnpacked{ .reason = "cannot read the archive: " + failure.message(), .code = failure });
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
    return { .reason = Tar::describeExtractError(error), .code = Tar::systemFailureOf(error) };
}

template <typename DecodeError>
NotUnpacked unpackFailure(const DecodeError& error)
{
    return std::visit([]<typename Alternative>(const Alternative& alternative) -> NotUnpacked {
        if constexpr (IsOneOf<Alternative, Xz::CannotReadFile, Gz::CannotReadFile>) {
            return { .reason = "cannot read the archive: " + alternative.code.message(), .code = alternative.code };
        } else if constexpr (IsOneOf<Alternative, Xz::NotAnXzFile, Gz::NotAGzipFile, Xz::CorruptData, Gz::CorruptData>) {
            return { .reason = "the archive is corrupt", .code = {} };
        } else if constexpr (IsOneOf<Alternative, Xz::TruncatedData, Gz::TruncatedData>) {
            return { .reason = "the archive ends too soon", .code = {} };
        } else if constexpr (IsOneOf<Alternative, Xz::OutOfMemory, Gz::OutOfMemory>) {
            return { .reason = "not enough memory to decode the archive", .code = std::make_error_code(std::errc::not_enough_memory) };
        } else {
            return { .reason = "decoding the archive stopped", .code = {} };
        }
    }, error);
}

template <typename DecodeError>
using Decoder = std::function<std::expected<void, DecodeError>(const std::filesystem::path&, const std::function<bool(std::string_view)>&)>;

template <typename DecodeError>
std::expected<void, NotUnpacked> extract(const std::filesystem::path& file, const std::filesystem::path& directory, const Decoder<DecodeError>& decode)
{
    auto extractor = Tar::Extractor::into(directory);
    if (! extractor.has_value()) {
        return std::unexpected(unpackFailure(extractor.error()));
    }
    std::optional<Tar::ExtractError> extractFailure;
    const auto decoded = decode(file, [&extractor, &extractFailure](const std::string_view piece) {
        auto fed = extractor->feed(piece);
        if (! fed.has_value()) {
            extractFailure = std::move(fed.error());
            return false;
        }
        return true;
    });
    if (extractFailure.has_value()) {
        return std::unexpected(unpackFailure(*extractFailure));
    }
    if (! decoded.has_value()) {
        return std::unexpected(unpackFailure(decoded.error()));
    }
    if (auto finished = extractor->finish(); ! finished.has_value()) {
        return std::unexpected(unpackFailure(finished.error()));
    }
    return {};
}

}  // anonymous namespace

std::expected<void, NotUnpacked> unpack(const std::filesystem::path& file, const std::filesystem::path& directory)
{
    const auto compression = compressionOf(file);
    if (! compression.has_value()) {
        return std::unexpected(compression.error());
    }
    switch (*compression) {
    case Compression::Xz:
        return extract<Xz::DecodeError>(file, directory, Xz::decodeFile);
    case Compression::Gzip:
        return extract<Gz::DecodeError>(file, directory, Gz::decodeFile);
    case Compression::Unknown:
        break;
    }
    return std::unexpected(NotUnpacked{ .reason = "the archive is neither an xz nor a gzip file", .code = {} });
}

}  // namespace scrap::Archive
