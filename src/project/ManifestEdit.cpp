#include "project/ManifestEdit.h"

#include "project/DependencyParser.h"
#include "project/Manifest.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Project {

namespace {

constexpr std::string_view DependenciesKey = "dependencies";

/// The characters a key is written with outside quotes.
constexpr std::string_view BareKeyCharacters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

/// What may stand before a statement: blanks, and the bytes of a byte order mark.
constexpr std::string_view BeforeStatement = "\xEF\xBB\xBF \t\r\n";

enum class StatementKind : std::uint8_t {
    Blank,
    Comment,
    Header,
    KeyValue,
};

/**
 * One statement of a TOML text, with the whole lines it takes.
 */
struct Statement {
    StatementKind kind = StatementKind::Blank;
    std::vector<std::string> path;  ///< The table a header opens, or the key from the root that a value is given to.
    std::string_view lines;
};

using Statements = std::vector<Statement>;

/**
 * The length of the first line of @p text, its end included.
 */
std::size_t firstLineLength(const std::string_view text)
{
    const std::size_t end = text.find('\n');
    return (end == std::string_view::npos) ? text.size() : end + 1;
}

/**
 * The keys from the root to what the one statement read into @p root names.
 */
std::vector<std::string> pathOf(const toml::table& root)
{
    std::vector<std::string> path;
    const toml::table* table = &root;
    while (table != nullptr && ! table->empty() && ! table->is_inline()) {
        // What the iterator points at is kept in the iterator itself.
        const auto only = table->begin();
        path.emplace_back(only->first.str());
        table = only->second.as_table();
    }
    return path;
}

/**
 * The statements of @p text, or nothing when it is not TOML. A statement ends
 * with the first line at which it reads as TOML by itself.
 */
std::optional<Statements> statementsOf(const std::string_view text)
{
    Statements statements;
    std::vector<std::string> header;
    std::size_t begin = 0;
    while (begin < text.size()) {
        const std::string_view rest = text.substr(begin);
        std::size_t length = firstLineLength(rest);
        Statement statement{ .kind = StatementKind::Blank, .path = {}, .lines = rest.substr(0, length) };

        const std::size_t first = statement.lines.find_first_not_of(BeforeStatement);
        if (first != std::string_view::npos && statement.lines[first] == '#') {
            statement.kind = StatementKind::Comment;
        } else if (first != std::string_view::npos) {
            toml::parse_result parsed = toml::parse(statement.lines);
            while (! parsed && length < rest.size()) {
                length += firstLineLength(rest.substr(length));
                statement.lines = rest.substr(0, length);
                parsed = toml::parse(statement.lines);
            }
            if (! parsed) {
                return std::nullopt;
            }
            std::vector<std::string> path = pathOf(parsed.table());
            if (statement.lines[first] == '[') {
                statement.kind = StatementKind::Header;
                header = path;
                statement.path = std::move(path);
            } else {
                statement.kind = StatementKind::KeyValue;
                statement.path = header;
                statement.path.insert(statement.path.end(), path.begin(), path.end());
            }
        }
        statements.push_back(std::move(statement));
        begin += length;
    }
    return statements;
}

/**
 * Whether @p path is [dependencies] or below it.
 */
bool isInDependencies(const std::vector<std::string>& path)
{
    return ! path.empty() && path.front() == DependenciesKey;
}

/**
 * Whether @p statement declares the dependency @p name or a part of it.
 */
bool declares(const Statement& statement, const std::string_view name)
{
    return isInDependencies(statement.path) && statement.path.size() > 1 && statement.path[1] == name;
}

/**
 * Where the comments that stand right above @p position start.
 */
std::size_t startOfCommentsAbove(const Statements& statements, std::size_t position)
{
    while (position > 0 && statements[position - 1].kind == StatementKind::Comment) {
        --position;
    }
    return position;
}

/**
 * Where the first header from @p position on is, or the end.
 */
std::size_t nextHeader(const Statements& statements, const std::size_t position)
{
    const auto from = statements.begin() + static_cast<std::ptrdiff_t>(position);
    const auto header = std::ranges::find(from, statements.end(), StatementKind::Header, &Statement::kind);
    return static_cast<std::size_t>(std::distance(statements.begin(), header));
}

/**
 * The lines of @p statements from @p first to before @p last.
 */
std::string joined(const Statements& statements, const std::size_t first, const std::size_t last)
{
    std::string text;
    for (std::size_t index = first; index < last; ++index) {
        text += statements[index].lines;
    }
    return text;
}

/**
 * @p text as a basic string of TOML.
 */
std::string basicString(const std::string_view text)
{
    std::string result = "\"";
    for (const char ch : text) {
        if (ch == '"' || ch == '\\') {
            result += '\\';
            result += ch;
        } else if (static_cast<unsigned char>(ch) < 0x20 || ch == '\x7F') {
            result += std::format("\\u{:04X}", static_cast<unsigned int>(ch));
        } else {
            result += ch;
        }
    }
    result += '"';
    return result;
}

/**
 * A key of a declaration, and its value as TOML writes it.
 */
struct Setting {
    std::string_view key;
    std::string value;
};

/**
 * What declares @p dependency, but for its name.
 */
std::vector<Setting> settingsOf(const NewDependency& dependency)
{
    std::vector<Setting> settings;
    if (const auto* git = std::get_if<GitSource>(&dependency.source); git != nullptr) {
        settings.push_back({ .key = "git", .value = basicString(git->repository) });
        if (const auto key = gitPointKeyOf(git->point); key.has_value()) {
            settings.push_back({ .key = *key, .value = basicString(git->pointName) });
        }
    } else if (const auto* url = std::get_if<UrlSource>(&dependency.source); url != nullptr) {
        settings.push_back({ .key = "url", .value = basicString(url->url) });
        if (url->sha256.has_value()) {
            settings.push_back({ .key = "sha256", .value = basicString(*url->sha256) });
        }
    } else {
        settings.push_back({ .key = "path", .value = basicString(std::get<PathSource>(dependency.source).path.generic_string()) });
    }
    if (dependency.forwardsPublicSettings) {
        settings.push_back({ .key = "public", .value = "true" });
    }
    return settings;
}

/**
 * @p name as a key of TOML.
 */
std::string keyOf(const std::string& name)
{
    const bool bare = ! name.empty() && name.find_first_not_of(BareKeyCharacters) == std::string::npos;
    return bare ? name : basicString(name);
}

/**
 * The line that declares @p dependency in [dependencies].
 */
std::string lineOf(const NewDependency& dependency, const std::string_view lineEnd)
{
    std::string line = keyOf(dependency.name);
    std::string_view separator = " = { ";
    for (const Setting& setting : settingsOf(dependency)) {
        line += std::format("{}{} = {}", separator, setting.key, setting.value);
        separator = ", ";
    }
    line += " }";
    line += lineEnd;
    return line;
}

/**
 * The table that declares @p dependency.
 */
std::string tableOf(const NewDependency& dependency, const std::string_view lineEnd)
{
    std::string table = std::format("[{}.{}]{}", DependenciesKey, keyOf(dependency.name), lineEnd);
    for (const Setting& setting : settingsOf(dependency)) {
        table += std::format("{} = {}{}", setting.key, setting.value, lineEnd);
    }
    return table;
}

/**
 * How the lines of @p text end.
 */
std::string_view lineEndOf(const std::string_view text)
{
    return text.substr(0, firstLineLength(text)).ends_with("\r\n") ? "\r\n" : "\n";
}

/**
 * The table @p text holds, with the dependency @p name left out, or nothing
 * when it is not TOML.
 */
std::optional<toml::table> tableWithout(const std::string_view text, const std::string_view name)
{
    toml::parse_result parsed = toml::parse(text);
    if (! parsed) {
        return std::nullopt;
    }
    toml::table root = std::move(parsed).table();
    if (toml::table* dependencies = root[DependenciesKey].as_table(); dependencies != nullptr) {
        dependencies->erase(name);
        if (dependencies->empty()) {
            root.erase(DependenciesKey);
        }
    }
    return root;
}

/**
 * Whether @p one and @p other hold the same but for the dependency @p name.
 */
bool differOnlyIn(const std::string_view name, const std::string_view one, const std::string_view other)
{
    const auto first = tableWithout(one, name);
    const auto second = tableWithout(other, name);
    return first.has_value() && second.has_value() && *first == *second;
}

/**
 * Where what declares a dependency from @p first on ends: before the next
 * statement that is of something else. The comments and the empty lines after
 * the last one of the dependency are left out.
 */
std::size_t endOfDeclaration(const Statements& statements, const std::size_t first, const std::string_view name)
{
    std::size_t end = first + 1;
    for (std::size_t index = end; index < statements.size(); ++index) {
        const StatementKind kind = statements[index].kind;
        if (kind != StatementKind::Header && kind != StatementKind::KeyValue) {
            continue;
        }
        if (! declares(statements[index], name)) {
            break;
        }
        end = index + 1;
    }
    return end;
}

/**
 * How many comments stand right at @p position, the end of a table, and are not
 * those of the statement below.
 */
std::size_t commentsClosingTable(const Statements& statements, const std::size_t position)
{
    std::size_t end = position;
    while (end < statements.size() && statements[end].kind == StatementKind::Comment) {
        ++end;
    }
    const bool closesTable = (end == statements.size()) || (statements[end].kind == StatementKind::Blank);
    return closesTable ? end - position : 0;
}

/**
 * Add @p count lines that follow the @p before first ones to @p ranges, as part
 * of the last one when they go on from it.
 */
void addLines(std::vector<LineRange>& ranges, const std::size_t before, const std::size_t count)
{
    if (count == 0) {
        return;
    }
    if (! ranges.empty() && ranges.back().last == before) {
        ranges.back().last += count;
        return;
    }
    ranges.push_back(LineRange{ .first = before + 1, .last = before + count });
}

/**
 * Whether the statement at @p position is an empty line.
 */
bool isBlankAt(const Statements& statements, const std::size_t position)
{
    return position < statements.size() && statements[position].kind == StatementKind::Blank;
}

/**
 * Lines to add to a manifest, before its statement at a position.
 */
struct Insertion {
    std::size_t position = 0;
    std::string lines;
};

/**
 * @p table, to be added after the last of @p statements.
 */
Insertion atEnd(const Statements& statements, const std::string& table, const std::string_view lineEnd)
{
    const bool needsEmptyLine = ! statements.empty() && ! isBlankAt(statements, statements.size() - 1);
    return Insertion{ .position = statements.size(), .lines = std::format("{}{}", needsEmptyLine ? lineEnd : "", table) };
}

/**
 * Where @p line, which declares a dependency, goes in @p statements, with the
 * header and the empty line it needs there.
 */
Insertion insertionOf(const Statements& statements, const std::string& line, const std::string_view lineEnd)
{
    const auto isHeader = [](const Statement& statement) {
        return statement.kind == StatementKind::Header && isInDependencies(statement.path);
    };
    const auto own = std::ranges::find_if(statements, [&isHeader](const Statement& statement) {
        return isHeader(statement) && statement.path.size() == 1;
    });
    if (own != statements.end()) {
        std::size_t position = static_cast<std::size_t>(std::distance(statements.begin(), own)) + 1;
        const std::size_t end = nextHeader(statements, position);
        for (std::size_t index = position; index < end; ++index) {
            if (statements[index].kind == StatementKind::KeyValue) {
                position = index + 1;
            }
        }
        return Insertion{ .position = position, .lines = line };
    }

    const std::string table = std::format("[{}]{}{}", DependenciesKey, lineEnd, line);
    const auto below = std::ranges::find_if(statements, isHeader);
    if (below == statements.end()) {
        return atEnd(statements, table, lineEnd);
    }
    const auto first = static_cast<std::size_t>(std::distance(statements.begin(), below));
    return Insertion{ .position = startOfCommentsAbove(statements, first), .lines = std::format("{}{}", table, lineEnd) };
}

}  // anonymous namespace

std::optional<std::string> withDependency(const std::string_view text, const NewDependency& dependency)
{
    const auto statements = statementsOf(text);
    if (! statements.has_value()) {
        return std::nullopt;
    }
    const std::string_view lineEnd = lineEndOf(text);
    const Insertion insertion = (dependency.form == DeclarationForm::Table)
                                    ? atEnd(*statements, tableOf(dependency, lineEnd), lineEnd)
                                    : insertionOf(*statements, lineOf(dependency, lineEnd), lineEnd);

    std::string result = joined(*statements, 0, insertion.position);
    if (! result.empty() && ! result.ends_with('\n')) {
        result += lineEnd;
    }
    result += insertion.lines;
    result += joined(*statements, insertion.position, statements->size());

    if (! differOnlyIn(dependency.name, text, result)) {
        return std::nullopt;
    }
    return result;
}

std::optional<ManifestWithoutDependency> withoutDependency(const std::string_view text, const std::string_view name)
{
    const auto statements = statementsOf(text);
    if (! statements.has_value()) {
        return std::nullopt;
    }

    ManifestWithoutDependency result;
    bool found = false;
    std::size_t index = 0;
    while (index < statements->size()) {
        if (! declares((*statements)[index], name)) {
            result.text += (*statements)[index].lines;
            ++index;
            continue;
        }
        found = true;
        const std::size_t comments = index - startOfCommentsAbove(*statements, index);
        const auto linesAbove = static_cast<std::size_t>(std::ranges::count(result.text, '\n'));
        addLines(result.commentsKept, linesAbove - comments, comments);
        const std::size_t start = index;
        const bool blankAbove = (start == 0) || isBlankAt(*statements, start - 1);
        index = endOfDeclaration(*statements, index, name);
        if ((*statements)[start].kind == StatementKind::Header) {
            addLines(result.commentsKept, linesAbove, commentsClosingTable(*statements, index));
        }
        if (blankAbove && isBlankAt(*statements, index)) {
            ++index;
        } else if (blankAbove && start > 0 && index == statements->size()) {
            result.text.erase(result.text.size() - (*statements)[start - 1].lines.size());
        }
    }
    if (! found || ! differOnlyIn(name, text, result.text)) {
        return std::nullopt;
    }
    return result;
}

}  // namespace scrap::Project
