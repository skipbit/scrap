#include "command/ToolchainNaming.h"

#include "command/DependencyDiagnostic.h"
#include "command/Diagnostic.h"
#include "command/ProjectDiagnostic.h"
#include "command/RuntimeEnvironment.h"
#include "command/ToolchainDiagnostic.h"
#include "project/Lockfile.h"
#include "project/ProjectLoader.h"
#include "toolchain/GlobalConfigFile.h"
#include "toolchain/ScrapHomeLayout.h"
#include "toolchain/SystemCompiler.h"
#include "toolchain/ToolchainChoice.h"
#include "toolchain/ToolchainSpecifier.h"

#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace scrap::Command {

namespace {

/**
 * @p text, named by @p source, understood as a choice. A name that is no
 * choice is reported as the place that gave it.
 */
std::expected<NamedToolchain, std::string> parseNamed(std::string text, const ChoiceSource source)
{
    auto choice = Toolchain::parseToolchainChoice(text);
    if (! choice.has_value()) {
        switch (source) {
        case ChoiceSource::Variable:
        case ChoiceSource::VariableOverProject:
            return std::unexpected(renderToolchainVariableNotASpecifier(text, choice.error()));
        case ChoiceSource::Project:
        case ChoiceSource::FixedProject:
        case ChoiceSource::GlobalDefault:
            return std::unexpected(renderDiagnostic(describeNotASpecifier(text, choice.error())));
        }
        std::unreachable();
    }
    return NamedToolchain{ .text = std::move(text), .choice = std::move(*choice), .source = source };
}

/**
 * The version @p fixed holds, when it is one @p named names; otherwise
 * @p named.
 */
NamedToolchain narrowedBy(const std::optional<Project::LockedToolchain>& fixed, NamedToolchain named)
{
    const auto* names = std::get_if<Toolchain::ToolchainSpecifier>(&named.choice);
    if ((names == nullptr) || ! fixed.has_value()) {
        return named;
    }
    auto held = Toolchain::parseToolchainSpecifier(fixed->name);
    if (! held.has_value()) {
        return named;
    }
    Toolchain::ToolchainSpecifier& specifier = *held;
    if (! specifier.version.has_value() || ! names->matches(specifier.family, *specifier.version)) {
        return named;
    }
    specifier.exact = true;
    return NamedToolchain{ .text = fixed->name, .choice = std::move(specifier), .source = ChoiceSource::FixedProject };
}

/**
 * The toolchain of @p project for a build, with that of scrap.lock when no
 * SCRAP_TOOLCHAIN comes before it, or the error lines when the lockfile cannot
 * be read.
 */
std::expected<ProjectToolchain, std::string> toolchainOf(const RuntimeEnvironment& env, const Project::LoadedProject& project)
{
    ProjectToolchain toolchain{ .named = project.manifest.toolchain, .fixed = std::nullopt };
    if (! toolchain.named.has_value() || ! env.requestedToolchain.empty()) {
        return toolchain;
    }
    auto lockfile = Project::loadLockfile(project.root);
    if (! lockfile.has_value()) {
        return std::unexpected(renderLockfileError(lockfile.error()));
    }
    toolchain.fixed = std::move(*lockfile).value_or(Project::Lockfile{}).toolchain;
    return toolchain;
}

}  // anonymous namespace

std::string_view describeSource(const ChoiceSource source)
{
    switch (source) {
    case ChoiceSource::Variable:
        return "from SCRAP_TOOLCHAIN";
    case ChoiceSource::VariableOverProject:
        return "from SCRAP_TOOLCHAIN, overriding scrap.toml";
    case ChoiceSource::Project:
        return "from scrap.toml";
    case ChoiceSource::FixedProject:
        return "from scrap.toml, fixed by scrap.lock";
    case ChoiceSource::GlobalDefault:
        return "from the global default";
    }
    // Every source is answered above, so a source added without a word here
    // fails the build rather than being described as one of the others.
    std::unreachable();
}

namespace {

std::string_view describeOriginWith(const Toolchain::CompilerOrigin origin, const std::string_view fromVariable)
{
    switch (origin) {
    case Toolchain::CompilerOrigin::CompilerVariable:
        return fromVariable;
    case Toolchain::CompilerOrigin::DefaultOnPath:
        return "found on PATH";
    case Toolchain::CompilerOrigin::KnownName:
        return "found on PATH as a known name";
    }
    // Every origin is answered above, so an origin added without a word here
    // fails the build rather than being described as one of the others.
    std::unreachable();
}

}  // anonymous namespace

std::string_view describeOrigin(const Toolchain::CompilerOrigin origin)
{
    return describeOriginWith(origin, "from CXX");
}

std::string_view describeCOrigin(const Toolchain::CompilerOrigin origin)
{
    return describeOriginWith(origin, "from CC");
}

std::expected<std::optional<NamedToolchain>, std::string> namedAboveGlobalDefault(const RuntimeEnvironment& env, const ProjectToolchain& project)
{
    if (! env.requestedToolchain.empty()) {
        return parseNamed(env.requestedToolchain, project.named.has_value() ? ChoiceSource::VariableOverProject : ChoiceSource::Variable);
    }
    if (! project.named.has_value()) {
        return std::nullopt;
    }
    return parseNamed(*project.named, ChoiceSource::Project).transform([&project](NamedToolchain named) {
        return narrowedBy(project.fixed, std::move(named));
    });
}

std::expected<NamedAboveHere, std::string> namedAboveGlobalDefaultHere(const RuntimeEnvironment& env)
{
    const auto project = Project::loadProject(env.workingDirectory);
    if (! project.has_value() && ! std::holds_alternative<Project::ProjectNotFound>(project.error())) {
        return std::unexpected(renderProjectError(project.error()));
    }
    const auto toolchain = project.has_value() ? toolchainOf(env, *project) : ProjectToolchain{};
    if (! toolchain.has_value()) {
        return std::unexpected(toolchain.error());
    }
    auto above = namedAboveGlobalDefault(env, *toolchain);
    if (! above.has_value()) {
        if (! project.has_value()) {
            return NamedAboveHere{};
        }
        return std::unexpected(std::move(above.error()));
    }
    return NamedAboveHere{ .named = std::move(*above), .inProject = project.has_value() };
}

std::expected<std::optional<NamedToolchain>, std::string> namedGlobalDefault(const RuntimeEnvironment& env)
{
    if (! env.scrapHome.has_value()) {
        return std::nullopt;
    }
    const std::filesystem::path file = Toolchain::globalConfigFile(*env.scrapHome);
    const auto read = Toolchain::readGlobalDefaultFile(file);
    if (! read.has_value()) {
        return std::unexpected(renderGlobalConfigFileError(file, read.error()));
    }
    const std::optional<std::string>& globalDefault = *read;
    if (! globalDefault.has_value()) {
        return std::nullopt;
    }
    return parseNamed(*globalDefault, ChoiceSource::GlobalDefault);
}

std::expected<std::optional<NamedToolchain>, std::string> namedToolchain(const RuntimeEnvironment& env, const ProjectToolchain& project)
{
    auto above = namedAboveGlobalDefault(env, project);
    if ((! above.has_value()) || above->has_value()) {
        return above;
    }
    return namedGlobalDefault(env);
}

}  // namespace scrap::Command
