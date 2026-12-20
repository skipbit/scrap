#include "command/BuiltinCommandResolver.h"

#include "command/CommandCatalog.h"
#include "project/driver/DiskProjectFileSystem.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

using namespace scrap::Command;

namespace {

/// File system the resolver hands to the new command handler.
scrap::Project::DiskProjectFileSystem& diskFileSystem()
{
    static scrap::Project::DiskProjectFileSystem files;
    return files;
}

/**
 * Minimal HelpRenderer mock for BuiltinCommandResolver DI.
 */
class MockHelpRenderer : public HelpRenderer {
public:
    /**
     * Return a fixed global help string.
     */
    std::string renderGlobal([[maybe_unused]] std::span<const HelpEntry> entries) const override
    {
        return "global help";
    }

    /**
     * Return a fixed command help string.
     */
    std::string renderCommand([[maybe_unused]] std::string_view path, [[maybe_unused]] const CommandSpec& spec) const override
    {
        return "command help";
    }
};

/**
 * Minimal VersionRenderer mock for BuiltinCommandResolver DI.
 */
class MockVersionRenderer : public VersionRenderer {
public:
    /**
     * Return a fixed version string.
     */
    std::string render() const override
    {
        return "scrap 0.0.1-test";
    }
};

/**
 * Find an entry by name in a flat vector.
 */
const CommandEntry* findByName(const std::vector<CommandEntry>& entries, const std::string& name)
{
    auto it = std::ranges::find_if(entries, [&](const CommandEntry& e) {
        return e.spec.name == name;
    });
    return it != entries.end() ? &(*it) : nullptr;
}

}  // namespace

/**
 * Verify that help and version entries are always present.
 */
TEST(BuiltinCommandResolverTest, ReturnsHelpAndVersion)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    EXPECT_NE(findByName(entries, "help"), nullptr);
    EXPECT_NE(findByName(entries, "version"), nullptr);
}

/**
 * Verify that entries for all domain commands are present.
 */
TEST(BuiltinCommandResolverTest, ReturnsDomainCommands)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    EXPECT_NE(findByName(entries, "new"), nullptr);
    EXPECT_NE(findByName(entries, "build"), nullptr);
    EXPECT_NE(findByName(entries, "run"), nullptr);
    EXPECT_NE(findByName(entries, "clean"), nullptr);
    EXPECT_NE(findByName(entries, "toolchain"), nullptr);
}

/**
 * Verify that toolchain has install/list/select subcommands.
 */
TEST(BuiltinCommandResolverTest, ToolchainHasSubcommands)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    const auto* toolchain = findByName(entries, "toolchain");
    ASSERT_NE(toolchain, nullptr);
    EXPECT_EQ(toolchain->subcommands.size(), 7);
    EXPECT_NE(findByName(toolchain->subcommands, "list"), nullptr);
    EXPECT_NE(findByName(toolchain->subcommands, "info"), nullptr);
    EXPECT_NE(findByName(toolchain->subcommands, "install"), nullptr);
    EXPECT_NE(findByName(toolchain->subcommands, "uninstall"), nullptr);
    EXPECT_NE(findByName(toolchain->subcommands, "select"), nullptr);
    EXPECT_NE(findByName(toolchain->subcommands, "unselect"), nullptr);
    EXPECT_NE(findByName(toolchain->subcommands, "update"), nullptr);
}

/**
 * Verify that all entries from BuiltinCommandResolver have Builtin source.
 */
TEST(BuiltinCommandResolverTest, AllEntriesAreBuiltinSource)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    for (const auto& entry : entries) {
        EXPECT_EQ(entry.source, CommandSource::Builtin);
    }
}

/**
 * Verify that every built-in option that takes a value names it for help, and
 * no flag does.
 */
TEST(BuiltinCommandResolverTest, OptionsNameTheValueTheyTake)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    std::vector<const CommandEntry*> pending;
    pending.reserve(entries.size());
    for (const auto& entry : entries) {
        pending.push_back(&entry);
    }
    while (! pending.empty()) {
        const CommandEntry& entry = *pending.back();
        pending.pop_back();
        for (const auto& option : entry.spec.options.named) {
            SCOPED_TRACE(entry.spec.name + " --" + option.longName);
            EXPECT_EQ(option.valueName.empty(), option.type == OptionValueType::Bool);
        }
        for (const auto& sub : entry.subcommands) {
            pending.push_back(&sub);
        }
    }
}

/**
 * Verify that build takes an optional path to the project.
 */
TEST(BuiltinCommandResolverTest, BuildTakesAnOptionalPath)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    const auto* build = findByName(entries, "build");
    ASSERT_NE(build, nullptr);
    ASSERT_EQ(build->spec.options.positional.size(), 1);
    EXPECT_EQ(build->spec.options.positional[0].name, "path");
    EXPECT_FALSE(build->spec.options.positional[0].required);
}

/**
 * Verify that run takes an optional path to the project and the program's
 * arguments after "--".
 */
TEST(BuiltinCommandResolverTest, RunTakesAnOptionalPathAndTheProgramsArguments)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    const auto* run = findByName(entries, "run");
    ASSERT_NE(run, nullptr);
    ASSERT_EQ(run->spec.options.positional.size(), 1);
    EXPECT_EQ(run->spec.options.positional[0].name, "path");
    EXPECT_FALSE(run->spec.options.positional[0].required);
    ASSERT_TRUE(run->spec.options.trailing.has_value());
    EXPECT_EQ(run->spec.options.trailing->name, "args");
}

/**
 * Verify that clean takes an optional path to the project.
 */
TEST(BuiltinCommandResolverTest, CleanTakesAnOptionalPath)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    const auto* clean = findByName(entries, "clean");
    ASSERT_NE(clean, nullptr);
    ASSERT_EQ(clean->spec.options.positional.size(), 1);
    EXPECT_EQ(clean->spec.options.positional[0].name, "path");
    EXPECT_FALSE(clean->spec.options.positional[0].required);
}

/**
 * Verify that new takes the project name as a required positional.
 */
TEST(BuiltinCommandResolverTest, NewTakesARequiredProjectName)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    const auto* create = findByName(entries, "new");
    ASSERT_NE(create, nullptr);
    ASSERT_EQ(create->spec.options.positional.size(), 1);
    EXPECT_EQ(create->spec.options.positional[0].name, "project-name");
    EXPECT_TRUE(create->spec.options.positional[0].required);
}

/**
 * Each command on dependencies is also one of its own, with the same options.
 */
TEST(BuiltinCommandResolverTest, OffersTheDependencyCommandsWithoutTheirGroup)
{
    MockHelpRenderer helpRenderer;
    MockVersionRenderer versionRenderer;
    BuiltinCommandResolver resolver(helpRenderer, versionRenderer, diskFileSystem());
    const auto entries = resolver.resolve(RuntimeEnvironment{});

    const CommandEntry* const dependency = findByName(entries, "dependency");
    ASSERT_NE(dependency, nullptr);
    for (const std::string name : { "add", "remove", "update", "fetch" }) {
        const CommandEntry* const formal = findByName(dependency->subcommands, name);
        const CommandEntry* const alias = findByName(entries, name);

        ASSERT_NE(formal, nullptr) << name;
        ASSERT_NE(alias, nullptr) << name;
        EXPECT_EQ(alias->spec.description, formal->spec.description);
        EXPECT_EQ(alias->spec.options.named.size(), formal->spec.options.named.size());
        EXPECT_EQ(alias->spec.options.positional.size(), formal->spec.options.positional.size());
        EXPECT_NE(alias->createHandler(ParsedOptions{}), nullptr);
    }
}
