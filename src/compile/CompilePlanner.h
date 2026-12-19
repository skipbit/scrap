#pragma once

#include "compile/ArchiveCommand.h"
#include "compile/BuildProfile.h"
#include "compile/CompileCommand.h"
#include "compile/CompilerDriver.h"
#include "compile/LinkCommand.h"
#include "project/LanguageStandard.h"
#include "project/SourceCollector.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scrap::Compile {

/**
 * @brief What compiles the sources of one language of a build.
 */
template <typename Standard>
struct LanguageSettings {
    std::filesystem::path compiler;      ///< The compiler to run, absolute.
    CompilerDriver driver;               ///< How that compiler takes its options.
    Standard standard;                   ///< The standard the manifest states for the language.
    std::vector<std::string> arguments;  ///< What every compile of the language is given, such as the macOS SDK.
};

using CxxCompileSettings = LanguageSettings<Project::LanguageStandard>;
using CCompileSettings = LanguageSettings<Project::CStandard>;

/**
 * @brief What every command of one build shares.
 */
struct BuildSettings {
    std::filesystem::path projectRoot;                             ///< Where the commands run: the project root, absolute.
    std::filesystem::path buildDirectory;                          ///< Where they write, relative to the project root.
    CxxCompileSettings cxx;                                        ///< What compiles the C++ sources, and links and archives.
    BuildProfile profile;                                          ///< What the compiler is asked to build for.
    std::vector<std::filesystem::path> runtimeLibraryDirectories;  ///< Where executables are linked with and find the compiler's runtime libraries, absolute.
    std::vector<std::string> linkArguments;                        ///< What the toolchain needs on every link command.
    std::optional<CCompileSettings> c = std::nullopt;              ///< What compiles the C sources, when the build has any.
};

/**
 * @brief What compiles the C++ and the C sources of one target.
 */
struct TargetLanguages {
    CxxCompileSettings cxx;
    std::optional<CCompileSettings> c;  ///< Present when the build has C settings.
};

/**
 * @brief Decide what compiles the sources of a target: the languages of the
 *        build, at the standards of the project of the target.
 *
 * @param settings What the commands of the build share.
 * @param entry The target, as collectSources() returned it.
 * @return The languages of @p settings, at the standards of the dependency
 *         when @p entry is the target of one.
 */
[[nodiscard]] TargetLanguages languagesOf(const BuildSettings& settings, const Project::TargetSources& entry);

/**
 * @brief Decide the command that compiles each source of each target.
 *
 * Each command runs in the project root and names the source and the object
 * file relative to it, so a diagnostic reads "src/main.cpp:3:5". The object
 * file mirrors the source below obj/<target>/ in the build directory and
 * keeps its extension: a source shared by two targets is compiled once for
 * each, and src/a/x.cpp, src/b/x.cpp and src/x.cc stay apart.
 *
 * A command selects the standard as the driver spells it for its compiler,
 * or by the standard's own name when that compiler cannot build it, so the
 * compilation database still names the standard the manifest states. It
 * builds for the profile with the common warnings on, keeps colour in the
 * compiler's diagnostics where the driver knows how, takes the compile
 * arguments of the settings as written, and searches include/
 * for headers; the compiler passes over that directory when a project has
 * none. A source or include directory whose path starts with '-' or '@' is
 * written as ./<path>, so the compiler reads it as a file rather than as an
 * option or as a file of options.
 *
 * A C source is compiled the same way by the C compiler of @p settings,
 * with the C standard and the arguments given for C in place of the
 * toolchain's compile arguments, which choose a C++ library. Without C
 * settings, a C source is compiled as a C++ source is.
 *
 * The settings of the target follow: its include directories, then its
 * defines, then its compile flags. Within each kind come the target's own,
 * then its public ones, then the public ones of each library it uses, in
 * the order of its uses. A define is joined to -D, and a flag goes on as
 * written.
 *
 * Where the driver knows how, the compiler is then asked to list what the
 * compilation read in the object file's path with .d added. The source and
 * the object file come last. Each command also holds the directories it
 * names for headers: include/, then those of the settings, in their order.
 *
 * The target of a dependency is placed by where the dependency is: its
 * sources, its include/ and the directories of its settings are taken
 * against its root, it is compiled at the standards its project states, and
 * what it builds is written below deps/<name>/ in the build directory. What
 * uses a library of another project also searches the include/ of that
 * project, before the directories of its public settings. The compile flags
 * of a dependency that is fetched go on without what makes errors of
 * warnings, also where its public ones reach another target.
 *
 * @param settings What the commands of the build share.
 * @param targets Each target with its sources, as collectSources() returned them.
 * @return One command per source of each target, targets in the order given.
 */
[[nodiscard]] std::vector<CompileCommand> planCompileCommands(const BuildSettings& settings,
                                                              const std::vector<Project::TargetSources>& targets);

/**
 * @brief Where the executable of a target is written.
 *
 * @param buildDirectory The build directory, as BuildSettings holds it.
 * @param target The name of the executable target.
 * @return bin/<target> in the build directory.
 */
[[nodiscard]] std::filesystem::path executableFile(const std::filesystem::path& buildDirectory, std::string_view target);

/**
 * @brief Where the static library of a target is written.
 *
 * @param buildDirectory The build directory, as BuildSettings holds it.
 * @param target The name of the library target.
 * @return lib/lib<target>.a in the build directory.
 */
[[nodiscard]] std::filesystem::path libraryFile(const std::filesystem::path& buildDirectory, std::string_view target);

/**
 * @brief Where what a dependency builds is written.
 *
 * @param buildDirectory The build directory, as BuildSettings holds it.
 * @param dependency The name of the dependency.
 * @return deps/<dependency> in the build directory.
 */
[[nodiscard]] std::filesystem::path dependencyDirectory(const std::filesystem::path& buildDirectory, std::string_view dependency);

/**
 * @brief Decide the command that archives each library.
 *
 * A library is written to lib/lib<target>.a in the build directory, or below
 * deps/<name>/ there for a dependency, from the object files
 * planCompileCommands() gives its sources, in the same order.
 * The command also holds those object files as its inputs.
 *
 * @param settings What the commands of the build share.
 * @param archiver The archiver to run, as findArchiver() found it.
 * @param targets Each target with its sources, as collectSources() returned them.
 * @return One command per library, in the order the targets were given.
 */
[[nodiscard]] std::vector<ArchiveCommand> planArchiveCommands(const BuildSettings& settings,
                                                              const std::filesystem::path& archiver,
                                                              const std::vector<Project::TargetSources>& targets);

/**
 * @brief Decide the command that links each executable.
 *
 * An executable is written to bin/<target> in the build directory. Each of
 * the runtime library directories is searched for libraries and embedded
 * in it as a run-time search path, in the order given, and passed to the
 * linker whole, so a comma in one does not split it. The link arguments of
 * the settings follow as written. It is linked from the object files
 * planCompileCommands() gives its sources, in the same order,
 * followed by the libraries among @p targets it links, in the order of its
 * links, one that another build system builds as each of its files. The link flags of the executable come next, then the public ones of
 * those libraries, after every archive so a -l among them resolves what an
 * archive needs. The command also holds the object files and the libraries
 * as its inputs.
 *
 * @param settings What the commands of the build share.
 * @param targets Each target with its sources, as collectSources() returned them.
 * @return One command per executable, in the order the targets were given.
 */
[[nodiscard]] std::vector<LinkCommand> planLinkCommands(const BuildSettings& settings,
                                                        const std::vector<Project::TargetSources>& targets);

}  // namespace scrap::Compile
