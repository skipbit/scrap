#include "command/Application.h"

#include "command/CommandCatalog.h"
#include "command/CommandDispatch.h"
#include "command/CommandEntry.h"
#include "command/CommandResolver.h"
#include "command/CommandSource.h"
#include "command/ExitCode.h"
#include "command/ExternalInvocation.h"
#include "command/HelpRenderer.h"
#include "command/HelpRequest.h"
#include "command/ParseResult.h"
#include "command/ParserAdapter.h"
#include "command/PrintableText.h"
#include "command/RuntimeEnvironment.h"
#include "command/VersionRenderer.h"

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Command {

namespace {

/**
 * Leave out the external commands whose names the parser refuses, warning
 * about each: one such file on the search path would stop every command.
 */
std::vector<CommandEntry> usableEntries(std::vector<CommandEntry> entries, const ParserAdapter& parser)
{
    std::vector<CommandEntry> usable;
    usable.reserve(entries.size());
    for (auto& entry : entries) {
        if ((entry.source == CommandSource::External) && (! parser.acceptsName(entry.spec.name))) {
            std::cerr << "warning: command '" << printableText(entry.spec.name) << "' cannot be used as a command name; ignoring " << printablePath(entry.location) << "\n";
            continue;
        }
        usable.push_back(std::move(entry));
    }
    return usable;
}

/**
 * Write a message from the parser with the command that lists the usage.
 *
 * The parser writes what the user typed into its message, so the message
 * reaches the terminal as text rather than as instructions.
 */
void reportParseError(std::string_view message)
{
    std::cerr << printableText(message) << "\n";
    std::cerr << "Run 'scrap --help' for usage information.\n";
}

}  // anonymous namespace

/**
 * Construct with parser and renderer dependencies.
 */
Application::Application(std::unique_ptr<ParserAdapter> parser,
                         std::unique_ptr<HelpRenderer> helpRenderer,
                         std::unique_ptr<VersionRenderer> versionRenderer)
    : _parser(std::move(parser))
    , _helpRenderer(std::move(helpRenderer))
    , _versionRenderer(std::move(versionRenderer))
{
}

Application::~Application() = default;
Application::Application(Application&&) noexcept = default;
Application& Application::operator=(Application&&) noexcept = default;

/**
 * Register a command resolver for the Resolve phase.
 */
void Application::addResolver(std::unique_ptr<CommandResolver> resolver)
{
    _resolvers.push_back(std::move(resolver));
}

/**
 * Execute the four-phase CLI pipeline: Resolve, Configure, Parse, Execute.
 */
int Application::run(std::span<const char* const> argv, const RuntimeEnvironment& env)
{
    // Phase 1: Resolve - collect CommandEntry trees from all resolvers.
    CommandCatalog catalog;
    for (auto& resolver : _resolvers) {
        catalog.addEntries(usableEntries(resolver->resolve(env), *_parser));
    }

    // The arguments of an external command are its own, so the parser sees none.
    const auto words = argv.subspan(std::min<std::size_t>(argv.size(), 1));
    if (const auto external = externalInvocation(catalog, std::vector<std::string>(words.begin(), words.end()))) {
        return dispatch(catalog, env, *external);
    }

    // Phase 2: Configure - derive CommandSpec tree and feed to parser.
    auto specTree = catalog.specs();
    _parser->configure(specTree);

    // Phase 3: Parse - parse argv into a ParseResult.
    auto result = _parser->parse(argv);

    // Phase 4: Execute - dispatch based on ParseResult.
    if (result.has_value()) {
        return dispatch(catalog, env, *result);
    }

    return std::visit([&](const auto& value) -> int {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, ParseDirective>) {
            return handleDirective(catalog, env, value);
        } else if constexpr (std::is_same_v<T, ParseFailure>) {
            return handleFailure(value);
        } else {
            return handleFault(value);
        }
    }, result.error());
}

/**
 * Handle a ParseDirective (help or version request).
 */
int Application::handleDirective(const CommandCatalog& catalog, const RuntimeEnvironment& env, const ParseDirective& directive)
{
    switch (directive.kind) {
    case ParseDirectiveKind::HelpRequested:
        // An external command would run without the arguments it was given.
        if (directive.unexpected.has_value() && externalInvocation(catalog, directive.target).has_value()) {
            return handleFailure(*directive.unexpected);
        }
        return showHelp(*_helpRenderer, catalog, env, directive.target);
    case ParseDirectiveKind::VersionRequested:
        std::cout << _versionRenderer->render() << "\n";
        return 0;
    }
    return 1;
}

/**
 * Handle a ParseFailure, a usage error: it ends with status 2.
 */
int Application::handleFailure(const ParseFailure& failure)
{
    reportParseError(failure.message);
    return UsageErrorExitCode;
}

/**
 * Handle a ParserFault, a fault rather than a usage error: it ends with status 1.
 */
int Application::handleFault(const ParserFault& fault)
{
    reportParseError(fault.message);
    return 1;
}

}  // namespace scrap::Command
