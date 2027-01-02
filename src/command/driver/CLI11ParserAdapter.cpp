#include "command/driver/CLI11ParserAdapter.h"

#include "command/CommandSpec.h"
#include "command/OptionSchema.h"
#include "command/ParseResult.h"
#include "command/ParsedOptions.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <expected>  // IWYU pragma: keep
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace scrap::Command {

// =============================================================================
// Storage helpers - allocated per parse() call so that parse() stays const.
// =============================================================================

/**
 * One positional's value and the option CLI11 registered for it, whose
 * count tells a given argument from an omitted one.
 *
 * The option belongs to the CLI::App built in parse(), so a slot is read
 * only while that app is alive.
 */
struct PositionalSlot {
    std::string value;
    std::vector<std::string> values;  ///< Written instead of value when the positional repeats.
    bool repeats = false;
    const CLI::Option* option = nullptr;
};

/**
 * One named option's value and the option CLI11 registered for it, whose
 * count tells a value given from one omitted.
 *
 * The option belongs to the CLI::App built in parse(), so a slot is read
 * only while that app is alive.
 */
template <typename T>
struct NamedSlot {
    T value{};
    const CLI::Option* option = nullptr;
    bool hasDefault = false;  ///< The spec declares a default, which an omitted option carries.
};

/**
 * Holds mutable value slots that CLI11 writes into during parsing.
 *
 * One instance is created per CommandSpec node in the spec tree.
 * After CLI11 finishes parsing, the values are harvested into a
 * ParsedOptions struct. It also keeps, copied from the spec, whether the
 * command takes the arguments after "--".
 *
 * Positionals use std::deque so that push_back never invalidates
 * the references that CLI11 holds to earlier elements.
 */
struct OptionStorage {
    std::unordered_map<std::string, NamedSlot<bool>> bools;
    std::unordered_map<std::string, NamedSlot<std::int64_t>> ints;
    std::unordered_map<std::string, NamedSlot<std::string>> strings;
    std::unordered_map<std::string, NamedSlot<std::vector<std::string>>> stringLists;
    std::deque<PositionalSlot> positionals;
    bool takesTrailing = false;  ///< Copied from the spec, not written by CLI11.
};

// =============================================================================
// Impl
// =============================================================================

class CLI11ParserAdapter::Impl {
public:
    std::vector<CommandSpec> specs;
};

// =============================================================================
// Free helpers (internal linkage)
// =============================================================================

namespace {

/**
 * The slot for @p def in @p slots, holding its declared default.
 *
 * CLI11 writes a slot only when its option is given, so an omitted option
 * keeps the default. A default of another type than the option throws.
 */
template <typename T>
NamedSlot<T>& slotFor(std::unordered_map<std::string, NamedSlot<T>>& slots, const OptionDef& def)
{
    auto& slot = slots[def.longName];
    if (def.defaultValue.has_value()) {
        slot.value = std::get<T>(*def.defaultValue);
        slot.hasDefault = true;
    }
    return slot;
}

/**
 * What is wrong with @p input as a whole number of 1 or more written in
 * decimal digits, or nothing when it is one.
 */
std::string problemWithANumberOfOneOrMore(const std::string& input)
{
    std::int64_t value = 0;
    const char* const end = input.data() + input.size();
    const auto [stopped, error] = std::from_chars(input.data(), end, value);
    // from_chars takes a leading '-', and no '+' or space.
    const bool unsignedText = ! input.empty() && (input.front() != '-');
    if (unsignedText && (error == std::errc{}) && (stopped == end) && (value >= 1)) {
        return {};
    }
    if (unsignedText && (error == std::errc::result_out_of_range) && (stopped == end)) {
        return "must be at most " + std::to_string(std::numeric_limits<std::int64_t>::max()) + ", not '" + input + "'";
    }
    return "must be a whole number of 1 or more, not '" + input + "'";
}

/**
 * Register one OptionDef as a CLI11 option or flag.
 *
 * Writes the parsed value into @p storage so it can be harvested
 * after CLI11 returns.
 */
void addOption(CLI::App& app, const OptionDef& def, OptionStorage& storage)
{
    // Build the flag/option name string (e.g. "--verbose,-v").
    std::string nameStr = "--" + def.longName;
    if (def.shortName.has_value()) {
        nameStr += ",-";
        nameStr += *def.shortName;
    }

    switch (def.type) {
    case OptionValueType::Bool: {
        auto& slot = slotFor(storage.bools, def);
        slot.option = app.add_flag(nameStr, slot.value, def.description);
        break;
    }
    case OptionValueType::Int64:
    case OptionValueType::PositiveInt64: {
        auto& slot = slotFor(storage.ints, def);
        auto* opt = app.add_option(nameStr, slot.value, def.description);
        slot.option = opt;
        if (def.required) {
            opt->required();
        }
        if (def.type == OptionValueType::PositiveInt64) {
            opt->check(CLI::Validator{ problemWithANumberOfOneOrMore, "NUMBER" });
        }
        break;
    }
    case OptionValueType::String: {
        auto& slot = slotFor(storage.strings, def);
        auto* opt = app.add_option(nameStr, slot.value, def.description);
        slot.option = opt;
        if (def.required) {
            opt->required();
        }
        if (! def.choices.empty()) {
            opt->check(CLI::IsMember(def.choices));
        }
        break;
    }
    case OptionValueType::StringList: {
        auto& slot = slotFor(storage.stringLists, def);
        auto* opt = app.add_option(nameStr, slot.value, def.description);
        slot.option = opt;
        opt->expected(-1);
        if (def.required) {
            opt->required();
        }
        break;
    }
    }
}

/**
 * Register one PositionalDef as a CLI11 positional argument.
 */
void addPositional(CLI::App& app, const PositionalDef& def, OptionStorage& storage)
{
    storage.positionals.emplace_back();
    auto& slot = storage.positionals.back();
    slot.repeats = def.repeats;
    auto* opt = def.repeats ? app.add_option(def.name, slot.values, def.description) : app.add_option(def.name, slot.value, def.description);
    if (def.required) {
        opt->required();
    }
    slot.option = opt;
}

/**
 * Map a CommandSpec tree onto CLI11 subcommands iteratively (BFS).
 */
// NOLINTNEXTLINE(readability-function-size) - iterative BFS requires local struct + loop state
void addSubcommands(CLI::App& root,
                    const std::vector<CommandSpec>& rootSpecs,
                    std::unordered_map<const CLI::App*, std::unique_ptr<OptionStorage>>& storageMap)
{
    struct Pending {
        CLI::App* parent;
        const std::vector<CommandSpec>* specs;
    };

    std::vector<Pending> current;
    current.push_back({ &root, &rootSpecs });

    while (! current.empty()) {
        std::vector<Pending> next;
        for (auto& [parent, specs] : current) {
            for (const auto& spec : *specs) {
                auto* sub = parent->add_subcommand(spec.name, spec.description);

                auto storage = std::make_unique<OptionStorage>();
                for (const auto& opt : spec.options.named) {
                    addOption(*sub, opt, *storage);
                }
                for (const auto& pos : spec.options.positional) {
                    addPositional(*sub, pos, *storage);
                }
                storage->takesTrailing = spec.options.trailing.has_value();
                storageMap[sub] = std::move(storage);

                if (! spec.subcommands.empty()) {
                    next.push_back({ sub, &spec.subcommands });
                }
            }
        }
        current = std::move(next);
    }
}

/**
 * The parsed subcommand chain below @p app, outermost first.
 *
 * Starts from @p app and follows the first parsed child at each level.
 * get_subcommands() without arguments lists only the parsed ones.
 */
std::vector<const CLI::App*> parsedChain(const CLI::App& app)
{
    std::vector<const CLI::App*> chain;
    const CLI::App* current = &app;

    while (true) {
        const auto subcommands = current->get_subcommands();
        if (subcommands.empty()) {
            break;
        }

        chain.push_back(subcommands.front());
        current = subcommands.front();
    }

    return chain;
}

/**
 * The names of the commands in @p chain, in the same order.
 */
std::vector<std::string> namesOf(std::span<const CLI::App* const> chain)
{
    std::vector<std::string> names;
    for (const CLI::App* command : chain) {
        names.push_back(command->get_name());
    }
    return names;
}

/**
 * A word that CLI11 read as a command without naming it in full.
 */
struct DottedWord {
    std::size_t named = 0;  ///< The commands before it in the chain, each named by a word.
    std::string word;
};

/**
 * The word in @p words that CLI11 read as a command in @p chain without
 * naming it in full, or none.
 *
 * CLI11 reads "a.b" as the command "b" in "a", and "--a.f" as the option
 * "f" of "a". scrap takes neither form, so each command in the chain must
 * be named by a word of its own, in order.
 *
 * Words are matched by text alone. This holds while a command with
 * subcommands takes no option values or positionals, as no word given
 * to it as a value can then match the name of a command below it.
 */
std::optional<DottedWord> findDottedWord(std::span<const char* const> words, std::span<const CLI::App* const> chain)
{
    // The program name comes first and names no command.
    std::size_t next = 1;
    for (std::size_t index = 0; index < chain.size(); ++index) {
        const CLI::App* command = chain[index];
        const std::string& name = command->get_name();
        const auto rest = words.subspan(next);
        const auto named = std::ranges::find(rest, std::string_view{ name });
        if (named != rest.end()) {
            next += static_cast<std::size_t>(named - rest.begin()) + 1;
            continue;
        }
        const std::string prefix = name + '.';
        const auto dotted = std::ranges::find_if(rest, [&prefix](std::string_view word) {
            while (word.starts_with('-')) {
                word.remove_prefix(1);
            }
            return word.starts_with(prefix);
        });
        // Only the dot reads a command from a word that does not name it.
        return DottedWord{ index, (dotted != rest.end()) ? std::string{ *dotted } : name };
    }
    return std::nullopt;
}

/**
 * Harvest the named options of one type into @p opts: a value given on the
 * command line, or the declared default of one omitted. An option omitted
 * without a default is left out, so a handler tells it from any value.
 */
template <typename T>
void harvestNamed(const std::unordered_map<std::string, NamedSlot<T>>& slots, ParsedOptions& opts)
{
    for (const auto& [name, slot] : slots) {
        if ((slot.option->count() > 0) || slot.hasDefault) {
            opts.named[name] = slot.value;
        }
    }
}

/**
 * Harvest parsed values from OptionStorage into ParsedOptions.
 *
 * Only positionals given on the command line are harvested. CLI11 fills
 * positionals in order, so the omitted ones are the trailing ones and
 * each harvested value keeps its index.
 */
ParsedOptions harvestOptions(const OptionStorage& storage)
{
    ParsedOptions opts;

    harvestNamed(storage.bools, opts);
    harvestNamed(storage.ints, opts);
    harvestNamed(storage.strings, opts);
    harvestNamed(storage.stringLists, opts);

    for (const PositionalSlot& slot : storage.positionals) {
        if (slot.option->count() == 0) {
            continue;
        }
        if (slot.repeats) {
            opts.positional.insert(opts.positional.end(), slot.values.begin(), slot.values.end());
        } else {
            opts.positional.push_back(slot.value);
        }
    }
    return opts;
}

/**
 * Determine the help target from the parsed subcommand chain.
 *
 * When CLI11 throws CallForHelp, we need to know which subcommand
 * the user asked help for (e.g. "scrap toolchain list --help" -> target
 * "toolchain", "list"). The words a command left unparsed follow its name,
 * as they name no command below it; an option left over is not one of them.
 *
 * @param chain The parsed subcommand chain below @p app.
 * @return The names of the parsed subcommands, outermost first, each with
 *         the words it left over, or none for global help.
 */
std::vector<std::string> determineHelpTarget(const CLI::App& app, std::span<const CLI::App* const> chain)
{
    std::vector<std::string> target;
    const auto addLeftOver = [&target](const CLI::App& command) {
        for (std::string& word : command.remaining()) {
            if (! word.starts_with('-')) {
                target.push_back(std::move(word));
            }
        }
    };
    addLeftOver(app);
    for (const CLI::App* sub : chain) {
        target.push_back(sub->get_name());
        addLeftOver(*sub);
    }
    return target;
}

/**
 * The options the commands from @p app down @p chain left unparsed.
 */
std::vector<std::string> optionsLeftOver(const CLI::App& app, std::span<const CLI::App* const> chain)
{
    std::vector<std::string> options;
    const auto addLeftOver = [&options](const CLI::App& command) {
        for (std::string& word : command.remaining()) {
            if (word.starts_with('-')) {
                options.push_back(std::move(word));
            }
        }
    };
    addLeftOver(app);
    for (const CLI::App* sub : chain) {
        addLeftOver(*sub);
    }
    return options;
}

/**
 * The part of @p argv before the first "--", and what follows it.
 */
std::pair<std::span<const char* const>, std::vector<std::string>> splitAtSeparator(std::span<const char* const> argv)
{
    // The program name comes first and is never the separator.
    for (std::size_t index = 1; index < argv.size(); ++index) {
        if (std::string_view{ argv[index] } == "--") {
            return { argv.first(index), std::vector<std::string>(argv.begin() + static_cast<std::ptrdiff_t>(index) + 1, argv.end()) };
        }
    }
    return { argv, {} };
}

/**
 * The message for arguments after "--" given to a command that takes none.
 * It is worded as CLI11 words arguments it does not expect, singular for one,
 * and lists them in the order given.
 */
std::string describeUnexpected(const std::vector<std::string>& arguments)
{
    std::string message = (arguments.size() == 1) ? "The following argument was not expected:" : "The following arguments were not expected:";
    for (const std::string& argument : arguments) {
        message += ' ';
        message += argument;
    }
    return message;
}

/**
 * The usage error that refuses @p dotted.
 */
ParseFailure refusalOf(const DottedWord& dotted)
{
    return ParseFailure{ describeUnexpected({ dotted.word }) };
}

/**
 * What help asked for along with @p dotted becomes: help for the word as a
 * command, as for any word that names none, or a usage error for an option.
 */
ParseInterruption interruptHelpFor(std::span<const CLI::App* const> chain, const DottedWord& dotted)
{
    if (dotted.word.starts_with('-')) {
        return refusalOf(dotted);
    }
    auto target = namesOf(chain.first(dotted.named));
    target.push_back(dotted.word);
    return ParseDirective{ .kind = ParseDirectiveKind::HelpRequested, .target = std::move(target) };
}

/**
 * The request for help that @p app was given, with the arguments after "--"
 * in @p trailing.
 */
ParseDirective helpRequested(const CLI::App& app, std::span<const CLI::App* const> chain, const std::vector<std::string>& trailing)
{
    ParseDirective directive{ .kind = ParseDirectiveKind::HelpRequested, .target = determineHelpTarget(app, chain) };
    std::vector<std::string> unexpected = optionsLeftOver(app, chain);
    unexpected.insert(unexpected.end(), trailing.begin(), trailing.end());
    if (! unexpected.empty()) {
        directive.unexpected = ParseFailure{ describeUnexpected(unexpected) };
    }
    return directive;
}

}  // anonymous namespace

// =============================================================================
// CLI11ParserAdapter - public interface
// =============================================================================

CLI11ParserAdapter::CLI11ParserAdapter()
    : _impl(std::make_unique<Impl>())
{
}

CLI11ParserAdapter::~CLI11ParserAdapter() = default;
CLI11ParserAdapter::CLI11ParserAdapter(CLI11ParserAdapter&&) noexcept = default;
CLI11ParserAdapter& CLI11ParserAdapter::operator=(CLI11ParserAdapter&&) noexcept = default;

// --- configure ---------------------------------------------------------------

void CLI11ParserAdapter::configure(std::span<const CommandSpec> specs)
{
    _impl->specs.assign(specs.begin(), specs.end());
}

// --- acceptsName -------------------------------------------------------------

bool CLI11ParserAdapter::acceptsName(std::string_view name) const
{
    // CLI11 itself takes an empty name, so refusing one is this check's own rule.
    return (! name.empty()) && CLI::detail::valid_name_string(std::string{ name });
}

// --- parse -------------------------------------------------------------------

ParseResult CLI11ParserAdapter::parse(std::span<const char* const> argv) const
{
    // Build a temporary CLI::App from the stored specs.
    // Defined outside try so that catch blocks can inspect parsed state.
    CLI::App app{ "Modern C++ development tool", "scrap" };
    app.set_version_flag("--version,-V", "");
    app.require_subcommand(1);

    // Per-call storage map: CLI11 command -> OptionStorage.
    std::unordered_map<const CLI::App*, std::unique_ptr<OptionStorage>> storageMap;

    auto [beforeSeparator, trailing] = splitAtSeparator(argv);

    try {
        // Map the CommandSpec tree onto CLI11 subcommands and options.
        addSubcommands(app, _impl->specs, storageMap);

        // --- Parse ---------------------------------------------------------------
        // The arguments after "--" are set aside first, so each reaches the
        // command as written whatever it looks like.
        app.parse(static_cast<int>(beforeSeparator.size()), beforeSeparator.data());

    } catch (const CLI::CallForHelp&) {
        const auto chain = parsedChain(app);
        if (const auto dotted = findDottedWord(beforeSeparator, chain)) {
            return std::unexpected(interruptHelpFor(chain, *dotted));
        }
        return std::unexpected(ParseInterruption{ helpRequested(app, chain, trailing) });
    } catch (const CLI::CallForVersion&) {
        return std::unexpected(ParseInterruption{ ParseDirective{ .kind = ParseDirectiveKind::VersionRequested, .target = {} } });
    } catch (const CLI::CallForAllHelp&) {
        return std::unexpected(ParseInterruption{ ParseDirective{ .kind = ParseDirectiveKind::HelpRequested, .target = {} } });
    } catch (const CLI::ParseError& e) {
        // A command read through a dot is the error, whatever stopped the parse after it.
        if (const auto dotted = findDottedWord(beforeSeparator, parsedChain(app))) {
            return std::unexpected(ParseInterruption{ refusalOf(*dotted) });
        }
        return std::unexpected(ParseInterruption{ ParseFailure{ e.what() } });
    } catch (const std::exception& e) {
        // Catch remaining exceptions (e.g. bad_variant_access from
        // misconfigured OptionDef default values) and convert to a fault.
        return std::unexpected(ParseInterruption{ ParserFault{ e.what() } });
    }

    // --- Harvest results ---------------------------------------------------------
    const auto chain = parsedChain(app);
    if (const auto dotted = findDottedWord(beforeSeparator, chain)) {
        return std::unexpected(ParseInterruption{ refusalOf(*dotted) });
    }
    auto commandPath = namesOf(chain);

    ParsedOptions options;
    auto storageIt = chain.empty() ? storageMap.end() : storageMap.find(chain.back());
    const bool takesTrailing = (storageIt != storageMap.end()) && storageIt->second->takesTrailing;
    if ((! trailing.empty()) && (! takesTrailing)) {
        return std::unexpected(ParseInterruption{ ParseFailure{ describeUnexpected(trailing) } });
    }
    if (storageIt != storageMap.end()) {
        options = harvestOptions(*storageIt->second);
    }
    options.trailing = std::move(trailing);

    return CommandInvocation{ std::move(commandPath), std::move(options) };
}

}  // namespace scrap::Command
