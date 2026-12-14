#include "gz/GzFile.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <span>
#include <string_view>
#include <sys/types.h>
#include <system_error>
#include <unistd.h>
#include <vector>
#include <zconf.h>
#include <zlib.h>

namespace scrap::Gz {

namespace {

constexpr std::size_t BufferSize = std::size_t{ 1 } << 20U;

// The gzip header, and zlib's window size asking it to read one.
constexpr std::array<std::uint8_t, 2> Magic{ 0x1f, 0x8b };
constexpr int GzipWindowBits = MAX_WBITS + 16;

/// Closes the descriptor it holds.
class OpenFile {
public:
    explicit OpenFile(const int descriptor)
        : _descriptor{ descriptor }
    {
    }
    OpenFile(const OpenFile&) = delete;
    OpenFile& operator=(const OpenFile&) = delete;
    OpenFile(OpenFile&&) = delete;
    OpenFile& operator=(OpenFile&&) = delete;
    ~OpenFile()
    {
        ::close(_descriptor);
    }

    [[nodiscard]] int descriptor() const
    {
        return _descriptor;
    }

private:
    int _descriptor;
};

/// Ends the inflater it holds.
class Inflater {
public:
    Inflater() = default;
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;
    Inflater(Inflater&&) = delete;
    Inflater& operator=(Inflater&&) = delete;
    ~Inflater()
    {
        inflateEnd(&stream);
    }

    z_stream stream{};
};

ssize_t readRetrying(const int descriptor, std::vector<std::uint8_t>& buffer)
{
    while (true) {
        const ssize_t received = ::read(descriptor, buffer.data(), buffer.size());
        if (received >= 0 || errno != EINTR) {
            return received;
        }
    }
}

/// Hands on what @p stream decoded into @p decoded, and gives it the whole
/// buffer again. False when the consumer asked to stop.
bool handOn(z_stream& stream, std::vector<std::uint8_t>& decoded, const std::function<bool(std::string_view)>& consume)
{
    const std::size_t produced = decoded.size() - stream.avail_out;
    stream.next_out = decoded.data();
    stream.avail_out = static_cast<uInt>(decoded.size());
    return produced == 0 || consume(std::string_view{ reinterpret_cast<const char*>(decoded.data()), produced });
}

ssize_t readHeaderRetrying(const int descriptor, std::array<std::uint8_t, Magic.size()>& header)
{
    while (true) {
        const ssize_t received = ::pread(descriptor, header.data(), header.size(), 0);
        if (received >= 0 || errno != EINTR) {
            return received;
        }
    }
}

/**
 * Whether the file open at @p descriptor begins as a gzip file. A file shorter
 * than the header is judged by what it has, and ends up truncated.
 *
 * @return Nothing when it does, or what went wrong.
 */
std::expected<void, DecodeError> checkBeginsAsGzip(const int descriptor, const std::filesystem::path& file)
{
    std::array<std::uint8_t, Magic.size()> header{};
    const ssize_t received = readHeaderRetrying(descriptor, header);
    if (received < 0) {
        return std::unexpected(CannotReadFile{ file, { errno, std::generic_category() } });
    }
    if (! std::equal(header.begin(), header.begin() + received, Magic.begin())) {
        return std::unexpected(NotAGzipFile{ file });
    }
    return {};
}

/**
 * Reads the next piece of @p file into @p encoded and hands it to @p stream.
 *
 * @return True when there was more to read, false at the end of the file.
 */
std::expected<bool, DecodeError> feed(const int descriptor, const std::filesystem::path& file, std::vector<std::uint8_t>& encoded, z_stream& stream)
{
    const ssize_t received = readRetrying(descriptor, encoded);
    if (received < 0) {
        return std::unexpected(CannotReadFile{ file, { errno, std::generic_category() } });
    }
    stream.next_in = encoded.data();
    stream.avail_in = static_cast<uInt>(received);
    return received > 0;
}

/**
 * Checks that the rest of @p file, from what @p stream holds on, is zeros
 * alone.
 */
std::expected<void, DecodeError> checkOnlyZerosRemain(const int descriptor, const std::filesystem::path& file, std::vector<std::uint8_t>& encoded, z_stream& stream)
{
    while (true) {
        const std::span<const std::uint8_t> held{ stream.next_in, stream.avail_in };
        if (! std::ranges::all_of(held, [](const std::uint8_t byte) {
            return byte == 0;
        })) {
            return std::unexpected(CorruptData{ file });
        }
        const auto fed = feed(descriptor, file, encoded, stream);
        if (! fed) {
            return std::unexpected(fed.error());
        }
        if (! *fed) {
            return {};
        }
    }
}

/**
 * Gives @p stream more of @p file when it has used what it held, and reads
 * the zeros a file may end with after its last member.
 *
 * @return True while there is more to decode, false when the file ended
 *         after a whole member.
 */
std::expected<bool, DecodeError> refill(const int descriptor, const std::filesystem::path& file, std::vector<std::uint8_t>& encoded, z_stream& stream, const bool betweenMembers)
{
    if (stream.avail_in == 0) {
        const auto fed = feed(descriptor, file, encoded, stream);
        if (! fed) {
            return std::unexpected(fed.error());
        }
        if (! *fed && betweenMembers) {
            return false;
        }
        if (! *fed) {
            return std::unexpected(TruncatedData{ file });
        }
    }
    // No member begins with a zero, so one there starts the padding.
    if (betweenMembers && *stream.next_in == 0) {
        if (auto zeros = checkOnlyZerosRemain(descriptor, file, encoded, stream); ! zeros) {
            return std::unexpected(zeros.error());
        }
        return false;
    }
    return true;
}

DecodeError failureOf(const int result, const std::filesystem::path& file)
{
    if (result == Z_MEM_ERROR) {
        return OutOfMemory{ file };
    }
    return CorruptData{ file };
}

}  // anonymous namespace

std::expected<void, DecodeError> decodeFile(const std::filesystem::path& file, const std::function<bool(std::string_view)>& consume)
{
    const int descriptor = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (descriptor < 0) {
        return std::unexpected(CannotReadFile{ file, { errno, std::generic_category() } });
    }
    const OpenFile input{ descriptor };
    if (const auto checked = checkBeginsAsGzip(descriptor, file); ! checked) {
        return std::unexpected(checked.error());
    }

    Inflater inflater;
    z_stream& stream = inflater.stream;
    if (const int started = inflateInit2(&stream, GzipWindowBits); started != Z_OK) {
        return std::unexpected(failureOf(started, file));
    }

    std::vector<std::uint8_t> encoded(BufferSize);
    std::vector<std::uint8_t> decoded(BufferSize);
    stream.next_out = decoded.data();
    stream.avail_out = static_cast<uInt>(decoded.size());
    bool betweenMembers = false;

    while (true) {
        const auto more = refill(input.descriptor(), file, encoded, stream, betweenMembers);
        if (! more) {
            return std::unexpected(more.error());
        }
        if (! *more) {
            return {};
        }

        const int result = inflate(&stream, Z_NO_FLUSH);

        if ((stream.avail_out == 0 || result == Z_STREAM_END) && ! handOn(stream, decoded, consume)) {
            return std::unexpected(ConsumerStopped{});
        }

        if (result == Z_STREAM_END) {
            if (const int reset = inflateReset(&stream); reset != Z_OK) {
                return std::unexpected(failureOf(reset, file));
            }
            betweenMembers = true;
            continue;
        }
        if (result != Z_OK && result != Z_BUF_ERROR) {
            return std::unexpected(failureOf(result, file));
        }
        betweenMembers = false;
    }
}

}  // namespace scrap::Gz
