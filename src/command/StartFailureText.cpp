#include "command/StartFailureText.h"

#include "command/PermissionHint.h"
#include "command/PrintableText.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace scrap::Command {

namespace {

/**
 * The next step for an executable that could not be started, chosen by what
 * the operating system reported.
 */
std::string_view cannotStartHint(const std::error_code& code)
{
    if (code == std::errc::permission_denied || code == std::errc::operation_not_permitted) {
        return PermissionHint;
    }
    if (code == std::errc::argument_list_too_long) {
        return "hint: pass fewer or shorter arguments\n";
    }
    return "hint: check that the executable can be run on this system\n";
}

}  // anonymous namespace

std::string renderExecutableNotStarted(const std::filesystem::path& executable, const std::error_code& code)
{
    std::string text = "error: cannot run '";
    text += printablePath(executable);
    text += "': ";
    text += code.message();
    text += '\n';
    text += cannotStartHint(code);
    return text;
}

}  // namespace scrap::Command
