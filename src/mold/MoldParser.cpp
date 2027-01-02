#include "mold/MoldParser.h"

#include "mold/Mold.h"
#include "project/DependencyBuildParser.h"
#include "project/DependencyParser.h"
#include "project/ManifestError.h"
#include "project/ManifestFields.h"
#include "toolchain/HostEnvironment.h"
#include "toolchain/ToolchainVersion.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Mold {

namespace {

using Project::ManifestError;
using Project::StringField;

/// Keys a mold takes.
constexpr std::array<std::string_view, 17> KnownMoldKeys = Project::joinedKeys(std::array<std::string_view, 13>{ "name", "version", "revision", "kind", "license", "description", "homepage", "url", "sha256", "compat", "headers", "platforms", "dependencies" },
                                                                               Project::DependencyBuildKeys);

/// Keys the platforms table takes.
constexpr std::array<std::string_view, 2> KnownPlatformKeys{ "supported", "unsupported" };

/// Keys a dependency written as a table takes.
constexpr std::array<std::string_view, 2> KnownDependencyKeys{ "version", "public" };

/// What a header is relative to, as a message names it.
constexpr std::string_view IncludeDirectory = "a public include directory";

/**
 * Reads the parts of one mold, adding what is wrong with each to the errors.
 */
class MoldReader {
public:
    MoldReader(const std::filesystem::path& file, const toml::table& root)
        : _file(&file)
        , _root(&root)
    {
    }

    ParsedMold read()
    {
        Project::reportUnknownKeys(*_file, *_root, {}, KnownMoldKeys, _errors);
        Mold mold;
        mold.name = readName();
        mold.version = readVersion(*_root, {}, "version");
        const std::optional<std::uint64_t> revision = readRevision();
        mold.revision = revision.value_or(0);
        const std::optional<MoldKind> kind = readKind();
        mold.kind = kind.value_or(MoldKind::Library);
        mold.license = readRequired("license");
        mold.description = readOptional("description").value_or(std::string{});
        mold.homepage = readOptional("homepage").value_or(std::string{});
        mold.url = readRequired("url");
        mold.sha256 = readSha256();
        mold.compatibility = readCompatibility();
        mold.headers = readHeaders(kind == MoldKind::Library);
        mold.build = Project::readDependencyBuild(*_file, *_root, {}, _errors);
        mold.platforms = readPlatforms();
        mold.dependencies = readDependencies();

        std::optional<std::string> versionDirectory;
        if (! mold.version.empty() && revision.has_value()) {
            versionDirectory = versionDirectoryName(mold);
        }

        MoldPositions positions{ .name = positionOf("name"), .version = positionOf("version"), .dependencies = std::move(_dependencyPositions) };
        return ParsedMold{ .mold = std::move(mold), .positions = std::move(positions), .versionDirectory = std::move(versionDirectory), .errors = std::move(_errors) };
    }

private:
    void report(const toml::node& node, std::string key, std::string message)
    {
        _errors.push_back(Project::errorAt(*_file, node, std::move(key), std::move(message)));
    }

    [[nodiscard]] Project::SourcePosition positionOf(const std::string_view key) const
    {
        const toml::node* node = _root->get(key);
        return Project::toPosition((node != nullptr) ? node->source().begin : _root->source().begin);
    }

    std::string readRequired(const std::string_view key)
    {
        auto field = Project::keep(Project::requireString(*_file, *_root, {}, key), _errors);
        return field.has_value() ? std::move(field->value) : std::string{};
    }

    std::optional<std::string> readOptional(const std::string_view key)
    {
        const toml::node* node = _root->get(key);
        if (node == nullptr) {
            return std::nullopt;
        }
        auto field = Project::keep(Project::readString(*_file, *node, std::string{ key }), _errors);
        return field.has_value() ? std::optional{ std::move(field->value) } : std::nullopt;
    }

    /**
     * Whether @p field can name a package. A channel leaves out directories
     * whose names start with a dot.
     */
    bool isPackageName(const StringField& field, const std::string& key)
    {
        if (! Project::passes(Project::validateName(*_file, field, key), _errors)) {
            return false;
        }
        if (field.value.starts_with('.')) {
            report(*field.node, key, "must not start with a dot");
            return false;
        }
        return true;
    }

    std::string readName()
    {
        auto field = Project::keep(Project::requireString(*_file, *_root, {}, "name"), _errors);
        if (! field.has_value() || ! isPackageName(*field, "name")) {
            return {};
        }
        return std::move(field->value);
    }

    /**
     * Whether @p field is a version, which is numbers joined by dots.
     */
    bool isVersion(const StringField& field, const std::string& key)
    {
        if (! Toolchain::ToolchainVersion::parse(field.value).has_value()) {
            report(*field.node, key, "must be numbers joined by dots, such as 11.1.4");
            return false;
        }
        return true;
    }

    /**
     * The version at @p key of @p table, which must be there.
     */
    std::string readVersion(const toml::table& table, const std::string_view prefix, const std::string_view key)
    {
        auto field = Project::keep(Project::requireString(*_file, table, prefix, key), _errors);
        if (! field.has_value() || ! isVersion(*field, Project::dotted(prefix, key))) {
            return {};
        }
        return std::move(field->value);
    }

    /**
     * The revision, which is 0 when the mold states none, or nothing when what
     * it states is reported.
     */
    std::optional<std::uint64_t> readRevision()
    {
        const toml::node* node = _root->get("revision");
        if (node == nullptr) {
            return 0;
        }
        const auto value = node->value_exact<std::int64_t>();
        if (! value.has_value() || (*value < 0)) {
            report(*node, "revision", "must be a whole number of 0 or more");
            return std::nullopt;
        }
        return static_cast<std::uint64_t>(*value);
    }

    /**
     * The kind, which is a library when the mold states none, or nothing when
     * what it states is reported.
     */
    std::optional<MoldKind> readKind()
    {
        if (_root->get("kind") == nullptr) {
            return MoldKind::Library;
        }
        const std::optional<std::string> kind = readOptional("kind");
        if (! kind.has_value()) {
            return std::nullopt;
        }
        if (*kind == "library") {
            return MoldKind::Library;
        }
        if (*kind == "tool") {
            return MoldKind::Tool;
        }
        report(*_root->get("kind"), "kind", R"(unsupported kind; expected "library" or "tool")");
        return std::nullopt;
    }

    std::string readSha256()
    {
        const toml::node* node = _root->get("sha256");
        if (node == nullptr) {
            return readRequired("sha256");
        }
        return Project::keep(Project::parseSha256(*_file, *node, {}), _errors).value_or(std::string{});
    }

    std::optional<std::string> readCompatibility()
    {
        return (_root->get("compat") == nullptr) ? std::nullopt : std::optional{ readVersion(*_root, {}, "compat") };
    }

    /**
     * The headers, of which a library names one at least; @p required says the
     * mold is known to be one.
     */
    std::vector<std::filesystem::path> readHeaders(const bool required)
    {
        const toml::node* node = _root->get("headers");
        if (node == nullptr) {
            if (required) {
                report(*_root, "headers", "required key is missing; list what a user of the library includes");
            }
            return {};
        }
        if (const toml::array* items = node->as_array(); (items != nullptr) && items->empty()) {
            report(*node, "headers", "must name one header or more");
        }
        return Project::readPaths(*_file, *_root, {}, "headers", IncludeDirectory, _errors);
    }

    /**
     * The environments at @p key of @p table that a mold can name.
     */
    std::vector<StringField> readPlatformNames(const toml::table& table, const std::string_view key)
    {
        std::vector<StringField> names;
        for (StringField& field : Project::readStringArray(*_file, table, "platforms", key, _errors)) {
            const bool known = std::ranges::any_of(Toolchain::knownEnvironments(), [&field](const Toolchain::HostEnvironment& environment) {
                return environment.directoryName() == field.value;
            });
            if (! known) {
                std::string message = "'" + field.value + "' is not an environment scrap knows; expected one of";
                for (const Toolchain::HostEnvironment& environment : Toolchain::knownEnvironments()) {
                    message += ' ';
                    message += environment.directoryName();
                }
                report(*field.node, Project::dotted("platforms", key), std::move(message));
                continue;
            }
            names.push_back(std::move(field));
        }
        return names;
    }

    Platforms readPlatforms()
    {
        const toml::node* node = _root->get("platforms");
        if (node == nullptr) {
            return {};
        }
        const toml::table* table = node->as_table();
        if (table == nullptr) {
            report(*node, "platforms", "must be a table");
            return {};
        }
        Project::reportUnknownKeys(*_file, *table, "platforms", KnownPlatformKeys, _errors);

        Platforms platforms;
        for (StringField& field : readPlatformNames(*table, "supported")) {
            platforms.supported.push_back(std::move(field.value));
        }
        for (StringField& field : readPlatformNames(*table, "unsupported")) {
            if (std::ranges::contains(platforms.supported, field.value)) {
                report(*field.node, "platforms.unsupported", "'" + field.value + "' is also in platforms.supported");
            }
            platforms.unsupported.push_back(std::move(field.value));
        }
        return platforms;
    }

    /**
     * The dependency @p name that @p node declares: its version alone, or a
     * table with it.
     */
    MoldDependency readDependency(const std::string_view name, const toml::node& node)
    {
        const std::string key = Project::dotted("dependencies", name);
        MoldDependency dependency{ .name = std::string{ name }, .version = {} };
        if (node.is_string()) {
            auto field = Project::keep(Project::readString(*_file, node, key), _errors);
            if (field.has_value() && isVersion(*field, key)) {
                dependency.version = std::move(field->value);
            }
            return dependency;
        }
        const toml::table* table = node.as_table();
        if (table == nullptr) {
            report(node, key, "must be a version, or a table with one");
            return dependency;
        }
        Project::reportUnknownKeys(*_file, *table, key, KnownDependencyKeys, _errors);
        dependency.version = readVersion(*table, key, "version");
        dependency.forwardsPublicSettings = Project::keep(Project::parsePublic(*_file, *table, key), _errors).value_or(false);
        return dependency;
    }

    std::vector<MoldDependency> readDependencies()
    {
        const toml::node* node = _root->get("dependencies");
        if (node == nullptr) {
            return {};
        }
        const toml::table* table = node->as_table();
        if (table == nullptr) {
            report(*node, "dependencies", "must be a table");
            return {};
        }
        std::vector<MoldDependency> dependencies;
        for (const auto& [key, value] : *table) {
            const StringField name{ .value = std::string{ key.str() }, .node = &value };
            if (name.value.empty()) {
                report(value, "dependencies", "must not hold an empty name");
                continue;
            }
            if (! isPackageName(name, Project::dotted("dependencies", name.value))) {
                continue;
            }
            dependencies.push_back(readDependency(name.value, value));
            _dependencyPositions.emplace(name.value, Project::toPosition(key.source().begin));
        }
        return dependencies;
    }

    const std::filesystem::path* _file;
    const toml::table* _root;
    std::vector<ManifestError> _errors;
    std::map<std::string, Project::SourcePosition> _dependencyPositions;
};

}  // anonymous namespace

ParsedMold parseMold(const std::string_view text, const std::filesystem::path& file)
{
    const auto parsed = Project::parseToml(text, file);
    if (! parsed.has_value()) {
        ParsedMold broken;
        broken.errors.push_back(parsed.error());
        return broken;
    }
    return MoldReader{ file, *parsed }.read();
}

}  // namespace scrap::Mold
