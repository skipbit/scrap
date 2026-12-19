#include "compile/CompilePlanner.h"

#include "compile/ArchiveCommand.h"
#include "compile/BuildProfile.h"
#include "compile/CompileCommand.h"
#include "compile/CompilerDriver.h"
#include "compile/LinkCommand.h"
#include "compile/WarningErrors.h"
#include "project/Manifest.h"
#include "project/SourceCollector.h"
#include "toolchain/CommandArgument.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Compile {

namespace {

/// Directory below the build directory that holds object files.
constexpr std::string_view ObjectDirectory = "obj";

/// Directory below the build directory that holds executables.
constexpr std::string_view ExecutableDirectory = "bin";

/// Directory below the build directory that holds static libraries.
constexpr std::string_view LibraryDirectory = "lib";

/// Directory below the build directory that holds what each dependency builds.
constexpr std::string_view DependencyDirectory = "deps";

/// Directory the default layout keeps public headers in.
constexpr std::string_view HeaderDirectory = "include";

/// What a debug build asks of the compiler: debugging information, no
/// optimisation, and the common warnings.
constexpr std::array<std::string_view, 5> DebugOptions{ "-g", "-O0", "-Wall", "-Wextra", "-Wpedantic" };

/// What a release build asks of the compiler: optimisation, no assertions,
/// and the same warnings, some of which only optimisation brings out.
constexpr std::array<std::string_view, 5> ReleaseOptions{ "-O3", "-DNDEBUG", "-Wall", "-Wextra", "-Wpedantic" };

/**
 * The options that build for @p profile.
 */
std::span<const std::string_view> profileOptions(const BuildProfile profile)
{
    switch (profile) {
    case BuildProfile::Debug:
        return DebugOptions;
    case BuildProfile::Release:
        return ReleaseOptions;
    }
    std::unreachable();
}

/**
 * Where the sources and settings of @p entry are, relative to the project
 * root: its root when it is the target of a dependency, the project root
 * otherwise.
 */
std::filesystem::path rootOf(const Project::TargetSources& entry)
{
    return entry.dependency.has_value() ? entry.dependency->root : std::filesystem::path{};
}

/**
 * Where what @p entry builds is written: below deps/<name>/ in the build
 * directory when it is the target of a dependency, the build directory
 * otherwise.
 */
std::filesystem::path outputDirectoryOf(const BuildSettings& settings, const Project::TargetSources& entry)
{
    return entry.dependency.has_value() ? dependencyDirectory(settings.buildDirectory, entry.dependency->name) : settings.buildDirectory;
}

/**
 * Where @p source of @p entry is compiled to.
 */
std::filesystem::path objectFile(const BuildSettings& settings, const Project::TargetSources& entry, const std::filesystem::path& source)
{
    std::filesystem::path output = outputDirectoryOf(settings, entry) / ObjectDirectory / entry.target.name / source;
    output += ".o";
    return output;
}

/**
 * Where the library of @p entry is written.
 */
std::filesystem::path libraryFileOf(const BuildSettings& settings, const Project::TargetSources& entry)
{
    return libraryFile(outputDirectoryOf(settings, entry), entry.target.name);
}

/**
 * Where the compiler lists what the compilation writing @p object read.
 */
std::filesystem::path dependencyFileOf(const std::filesystem::path& object)
{
    std::filesystem::path file = object;
    file += ".d";
    return file;
}

/**
 * What compiles the sources of one language: the command line they share, up
 * to the source each compiles, and how their compiler takes its options.
 */
struct LanguageCompile {
    std::vector<std::string> shared;
    CompilerDriver driver;
};

/**
 * What compiles the sources of one language with the compiler of
 * @p language, at its standard and with its arguments, for @p profile.
 */
template <typename Standard>
LanguageCompile languageCompile(const LanguageSettings<Standard>& language, const BuildProfile profile)
{
    const CompilerDriver& driver = language.driver;
    std::vector<std::string> arguments{ language.compiler.string(), driver.standardOption(language.standard).value_or(standardNameOption(language.standard)) };
    const std::span<const std::string_view> options = profileOptions(profile);
    arguments.insert(arguments.end(), options.begin(), options.end());
    if (const auto color = driver.colorOption(); color.has_value()) {
        arguments.push_back(*color);
    }
    arguments.insert(arguments.end(), language.arguments.begin(), language.arguments.end());
    return LanguageCompile{ .shared = std::move(arguments), .driver = driver };
}

/**
 * What compiles the C++ and the C sources of one target.
 */
struct TargetCompile {
    LanguageCompile cxx;
    LanguageCompile c;
};

/**
 * What compiles the sources of @p entry: at the standards of its project,
 * and the C sources as the C++ ones without C settings.
 */
TargetCompile targetCompile(const BuildSettings& settings, const Project::TargetSources& entry)
{
    const TargetLanguages languages = languagesOf(settings, entry);
    LanguageCompile cxxCompile = languageCompile(languages.cxx, settings.profile);
    LanguageCompile cCompile = languages.c.transform([&settings](const CCompileSettings& given) {
        return languageCompile(given, settings.profile);
    })
                                   .value_or(cxxCompile);
    return TargetCompile{ .cxx = std::move(cxxCompile), .c = std::move(cCompile) };
}

/**
 * The libraries among @p targets that @p names names, in its order.
 */
std::vector<const Project::TargetSources*> librariesNamed(const std::vector<Project::LibraryName>& names, const std::vector<Project::TargetSources>& targets)
{
    std::vector<const Project::TargetSources*> libraries;
    for (const Project::LibraryName& name : names) {
        const auto found = std::ranges::find_if(targets, [&name](const Project::TargetSources& entry) {
            return (entry.target.kind == Project::TargetKind::Library) && (Project::libraryNameOf(entry) == name);
        });
        if (found != targets.end()) {
            libraries.push_back(&*found);
        }
    }
    return libraries;
}

/**
 * Settings that reach a command, with where the project that states them is.
 */
struct AppliedSettings {
    const Project::TargetSettings* settings;
    std::filesystem::path root;  ///< As rootOf() gives it.
    bool isFetched;              ///< Whether that project is fetched.
};

/**
 * Whether @p entry is the target of a dependency that is fetched.
 */
bool isFetched(const Project::TargetSources& entry)
{
    return entry.dependency.has_value() && entry.dependency->isFetched;
}

/**
 * The name of the fetched dependency @p entry is the target of, or nothing
 * for any other target.
 */
std::optional<std::string> fetchedDependencyOf(const Project::TargetSources& entry)
{
    if (entry.dependency.has_value() && entry.dependency->isFetched) {
        return entry.dependency->name;
    }
    return std::nullopt;
}

/**
 * @p flags as @p applied gives them to a compile: those of a fetched
 * dependency make no errors of warnings.
 */
std::vector<std::string> compileFlagsFrom(const AppliedSettings& applied, const std::vector<std::string>& flags)
{
    return applied.isFetched ? withoutWarningErrors(flags) : flags;
}

/**
 * The settings that reach the commands of @p entry, in the order they go on
 * the command line: its own, its public ones, then the public ones of each
 * library among @p targets that @p libraries names.
 */
std::vector<AppliedSettings> appliedSettings(const Project::TargetSources& entry,
                                             const std::vector<Project::LibraryName>& libraries,
                                             const std::vector<Project::TargetSources>& targets)
{
    std::vector<AppliedSettings> applied{ AppliedSettings{ .settings = &entry.target.settings, .root = rootOf(entry), .isFetched = isFetched(entry) },
                                          AppliedSettings{ .settings = &entry.target.publicSettings, .root = rootOf(entry), .isFetched = isFetched(entry) } };
    for (const Project::TargetSources* library : librariesNamed(libraries, targets)) {
        applied.push_back(AppliedSettings{ .settings = &library->target.publicSettings, .root = rootOf(*library), .isFetched = isFetched(*library) });
    }
    return applied;
}

/**
 * The directories a compilation of @p entry with @p applied names for
 * headers, in the order and the form its command names them: the default
 * one of its project, then those of @p applied in its order, each taken
 * against the root of the project that states it. The default directory of
 * another project comes before the first of its settings, as it holds the
 * public headers of that project.
 */
std::vector<std::filesystem::path> includeDirectories(const Project::TargetSources& entry, const std::vector<AppliedSettings>& applied)
{
    std::vector<std::filesystem::path> directories{ Toolchain::pathAsArgument(rootOf(entry) / HeaderDirectory) };
    for (const AppliedSettings& each : applied) {
        if (const std::filesystem::path headers = Toolchain::pathAsArgument(each.root / HeaderDirectory); ! std::ranges::contains(directories, headers)) {
            directories.push_back(headers);
        }
        for (const std::filesystem::path& directory : each.settings->includeDirectories) {
            directories.push_back(Toolchain::pathAsArgument(each.root / directory));
        }
    }
    return directories;
}

/**
 * The compile flags @p settings holds for sources of @p language alone.
 */
const std::vector<std::string>& languageCompileFlags(const Project::TargetSettings& settings, const Project::SourceLanguage language)
{
    switch (language) {
    case Project::SourceLanguage::Cxx:
        return settings.cxxCompileFlags;
    case Project::SourceLanguage::C:
        return settings.cCompileFlags;
    }
    std::unreachable();
}

/**
 * What a compilation adds after the shared arguments: @p includes, then the
 * defines, then the compile flags of @p applied, each kind in its order.
 */
std::vector<std::string> settingsCompileArguments(const std::vector<std::filesystem::path>& includes, const std::vector<AppliedSettings>& applied)
{
    std::vector<std::string> arguments;
    for (const std::filesystem::path& directory : includes) {
        arguments.insert(arguments.end(), { "-I", directory.string() });
    }
    for (const AppliedSettings& each : applied) {
        for (const std::string& define : each.settings->defines) {
            arguments.push_back("-D" + define);
        }
    }
    for (const AppliedSettings& each : applied) {
        const std::vector<std::string> flags = compileFlagsFrom(each, each.settings->compileFlags);
        arguments.insert(arguments.end(), flags.begin(), flags.end());
    }
    return arguments;
}

/**
 * The compile flags for @p language alone of @p applied, in its order.
 */
std::vector<std::string> languageCompileArguments(const std::vector<AppliedSettings>& applied, const Project::SourceLanguage language)
{
    std::vector<std::string> arguments;
    for (const AppliedSettings& each : applied) {
        const std::vector<std::string> flags = compileFlagsFrom(each, languageCompileFlags(*each.settings, language));
        arguments.insert(arguments.end(), flags.begin(), flags.end());
    }
    return arguments;
}

/**
 * What @p applied adds to a link, in the order of @p applied.
 */
std::vector<std::string> settingsLinkArguments(const std::vector<AppliedSettings>& applied)
{
    std::vector<std::string> arguments;
    for (const AppliedSettings& each : applied) {
        arguments.insert(arguments.end(), each.settings->linkFlags.begin(), each.settings->linkFlags.end());
    }
    return arguments;
}

/**
 * The object files planCompileCommands() gives the sources of @p entry, in
 * the same order.
 */
std::vector<std::string> objectFiles(const BuildSettings& settings, const Project::TargetSources& entry)
{
    std::vector<std::string> objects;
    objects.reserve(entry.sources.size());
    for (const std::filesystem::path& source : entry.sources) {
        objects.push_back(objectFile(settings, entry, source).string());
    }
    return objects;
}

}  // anonymous namespace

TargetLanguages languagesOf(const BuildSettings& settings, const Project::TargetSources& entry)
{
    TargetLanguages languages{ .cxx = settings.cxx, .c = settings.c };
    if (entry.dependency.has_value()) {
        languages.cxx.standard = entry.dependency->standard;
        if (languages.c.has_value()) {
            languages.c->standard = entry.dependency->cStandard;
        }
    }
    return languages;
}

std::vector<CompileCommand> planCompileCommands(const BuildSettings& settings, const std::vector<Project::TargetSources>& targets)
{
    std::vector<CompileCommand> commands;
    for (const Project::TargetSources& entry : targets) {
        const TargetCompile compile = targetCompile(settings, entry);
        const std::vector<AppliedSettings> applied = appliedSettings(entry, entry.uses, targets);
        const std::vector<std::filesystem::path> searched = includeDirectories(entry, applied);
        const std::vector<std::string> added = settingsCompileArguments(searched, applied);
        for (const std::filesystem::path& source : entry.sources) {
            const std::filesystem::path output = objectFile(settings, entry, source);
            const std::filesystem::path file = Toolchain::pathAsArgument(rootOf(entry) / source);

            const Project::SourceLanguage sourceLanguage = Project::languageOf(source);
            const LanguageCompile& language = (sourceLanguage == Project::SourceLanguage::C) ? compile.c : compile.cxx;
            std::vector<std::string> arguments = language.shared;
            arguments.insert(arguments.end(), added.begin(), added.end());
            const std::vector<std::string> languageAdded = languageCompileArguments(applied, sourceLanguage);
            arguments.insert(arguments.end(), languageAdded.begin(), languageAdded.end());
            const std::filesystem::path dependencies = dependencyFileOf(output);
            std::optional<std::filesystem::path> dependencyFile;
            if (const auto options = language.driver.dependencyFileOptions(dependencies); options.has_value()) {
                arguments.insert(arguments.end(), options->begin(), options->end());
                dependencyFile = dependencies;
            }
            arguments.insert(arguments.end(), { "-c", file.string(), "-o", output.string() });
            commands.push_back(CompileCommand{ .target = entry.target.name, .directory = settings.projectRoot, .file = file, .output = output, .arguments = std::move(arguments), .dependencyFile = std::move(dependencyFile), .searchedDirectories = searched, .fetchedDependency = fetchedDependencyOf(entry) });
        }
    }
    return commands;
}

std::filesystem::path executableFile(const std::filesystem::path& buildDirectory, std::string_view target)
{
    return buildDirectory / ExecutableDirectory / target;
}

std::filesystem::path libraryFile(const std::filesystem::path& buildDirectory, std::string_view target)
{
    std::filesystem::path file = buildDirectory / LibraryDirectory;
    file /= "lib" + std::string{ target } + ".a";
    return file;
}

std::filesystem::path dependencyDirectory(const std::filesystem::path& buildDirectory, const std::string_view dependency)
{
    return buildDirectory / DependencyDirectory / dependency;
}

std::vector<ArchiveCommand> planArchiveCommands(const BuildSettings& settings,
                                                const std::filesystem::path& archiver,
                                                const std::vector<Project::TargetSources>& targets)
{
    std::vector<ArchiveCommand> commands;
    for (const Project::TargetSources& entry : targets) {
        if (! Project::isArchived(entry)) {
            continue;
        }
        const std::filesystem::path output = libraryFileOf(settings, entry);

        std::vector<std::string> arguments{ archiver.string(), "rcs", output.string() };
        const std::vector<std::string> objects = objectFiles(settings, entry);
        arguments.insert(arguments.end(), objects.begin(), objects.end());
        commands.push_back(ArchiveCommand{ .target = entry.target.name,
                                           .directory = settings.projectRoot,
                                           .output = output,
                                           .arguments = std::move(arguments),
                                           .inputs = { objects.begin(), objects.end() } });
    }
    return commands;
}

std::vector<LinkCommand> planLinkCommands(const BuildSettings& settings, const std::vector<Project::TargetSources>& targets)
{
    std::vector<LinkCommand> commands;
    for (const Project::TargetSources& entry : targets) {
        if (entry.target.kind != Project::TargetKind::Executable) {
            continue;
        }
        const std::filesystem::path output = executableFile(settings.buildDirectory, entry.target.name);

        std::vector<std::string> arguments{ settings.cxx.compiler.string() };
        if (const auto color = settings.cxx.driver.colorOption(); color.has_value()) {
            arguments.push_back(*color);
        }
        for (const std::filesystem::path& directory : settings.runtimeLibraryDirectories) {
            arguments.insert(arguments.end(), { "-L", directory.string(), "-Xlinker", "-rpath", "-Xlinker", directory.string() });
        }
        arguments.insert(arguments.end(), settings.linkArguments.begin(), settings.linkArguments.end());
        std::vector<std::filesystem::path> inputs;
        for (const std::string& object : objectFiles(settings, entry)) {
            inputs.emplace_back(object);
        }
        for (const Project::TargetSources* library : librariesNamed(entry.links, targets)) {
            if (Project::isArchived(*library)) {
                inputs.push_back(libraryFileOf(settings, *library));
            }
            inputs.insert(inputs.end(), library->prebuiltLibraries.begin(), library->prebuiltLibraries.end());
        }
        for (const std::filesystem::path& input : inputs) {
            arguments.push_back(input.string());
        }
        const std::vector<std::string> added = settingsLinkArguments(appliedSettings(entry, entry.links, targets));
        arguments.insert(arguments.end(), added.begin(), added.end());
        arguments.insert(arguments.end(), { "-o", output.string() });
        commands.push_back(LinkCommand{
            .target = entry.target.name, .directory = settings.projectRoot, .output = output, .arguments = std::move(arguments), .inputs = std::move(inputs) });
    }
    return commands;
}

}  // namespace scrap::Compile
