#include "tar/TarErrorText.h"

#include "tar/TarExtractor.h"
#include "tar/TarReader.h"

#include <string>
#include <system_error>
#include <type_traits>
#include <variant>

namespace scrap::Tar {

namespace {

std::string describeReadError(const ReadError& error)
{
    return std::visit([]<typename Alternative>(const Alternative& alternative) -> std::string {
        if constexpr (std::is_same_v<Alternative, TruncatedArchive>) {
            return "the archive ends too soon";
        } else if constexpr (std::is_same_v<Alternative, InvalidHeader>) {
            return "the archive has an invalid header at offset " + std::to_string(alternative.offset);
        } else {
            return "the archive holds '" + alternative.path + "', a kind of entry that is not supported";
        }
    }, error);
}

/**
 * Whether @p code comes from what the archive holds, such as a member listed
 * twice or a hard link to a missing one: members go to a directory of their own.
 */
bool isFaultOfArchive(const std::error_code& code)
{
    return (code == std::errc::file_exists) || (code == std::errc::no_such_file_or_directory) || (code == std::errc::not_a_directory) || (code == std::errc::is_a_directory)
           || (code == std::errc::filename_too_long);
}

}  // anonymous namespace

std::string describeExtractError(const ExtractError& error)
{
    return std::visit([]<typename Alternative>(const Alternative& alternative) -> std::string {
        if constexpr (std::is_same_v<Alternative, ReadError>) {
            return describeReadError(alternative);
        } else if constexpr (std::is_same_v<Alternative, CannotOpenDirectory>) {
            return "cannot open '" + alternative.path.string() + "': " + alternative.code.message();
        } else if constexpr (std::is_same_v<Alternative, UnsafeMemberPath>) {
            return "the archive holds the unsafe path '" + alternative.path + "'";
        } else if constexpr (std::is_same_v<Alternative, UnsafeLinkTarget>) {
            return "the archive links '" + alternative.path + "' to '" + alternative.target + "', which is not allowed";
        } else {
            return "cannot write '" + alternative.path + "': " + alternative.code.message();
        }
    }, error);
}

std::error_code systemFailureOf(const ExtractError& error)
{
    return std::visit([]<typename Alternative>(const Alternative& alternative) -> std::error_code {
        if constexpr (std::is_same_v<Alternative, CannotOpenDirectory>) {
            return alternative.code;
        } else if constexpr (std::is_same_v<Alternative, CannotWriteMember>) {
            return isFaultOfArchive(alternative.code) ? std::error_code{} : alternative.code;
        } else {
            return {};
        }
    }, error);
}

}  // namespace scrap::Tar
