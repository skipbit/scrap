#include "command/Diagnostic.h"

#include <string>
#include <string_view>

namespace scrap::Command {

namespace {

/**
 * @p text as a line introduced by @p word.
 */
std::string line(const std::string_view word, const std::string_view text)
{
    std::string rendered{ word };
    rendered += ": ";
    rendered += text;
    rendered += '\n';
    return rendered;
}

/**
 * The lines of @p diagnostic, the first introduced by @p severity.
 */
std::string render(const std::string_view severity, const Diagnostic& diagnostic)
{
    std::string rendered = line(severity, diagnostic.error);
    for (const std::string& note : diagnostic.notes) {
        rendered += line("note", note);
    }
    for (const std::string& hint : diagnostic.hints) {
        rendered += line("hint", hint);
    }
    return rendered;
}

}  // anonymous namespace

std::string renderDiagnostic(const Diagnostic& diagnostic)
{
    return render("error", diagnostic);
}

std::string renderAsWarning(const Diagnostic& diagnostic)
{
    return render("warning", diagnostic);
}

}  // namespace scrap::Command
