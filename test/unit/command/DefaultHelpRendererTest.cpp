#include "command/DefaultHelpRenderer.h"

#include <gtest/gtest.h>

using namespace scrap::Command;

namespace {

/**
 * Helper to build a HelpEntry for testing.
 */
HelpEntry makeHelpEntry(const std::string& name,
                        CommandSource source,
                        const std::string& category = "",
                        const std::string& description = "")
{
    HelpEntry entry;
    entry.spec.name = name;
    entry.spec.description = description;
    entry.spec.category = category;
    entry.source = source;
    return entry;
}

}  // namespace

/**
 * Verify that entries are grouped under their category headers.
 */
TEST(DefaultHelpRendererTest, RenderGlobal_GroupsByCategory)
{
    DefaultHelpRenderer renderer;
    std::vector<HelpEntry> entries;
    entries.push_back(makeHelpEntry("build", CommandSource::Builtin, "Build Commands", "Build the project"));
    entries.push_back(makeHelpEntry("run", CommandSource::Builtin, "Build Commands", "Run the project"));
    entries.push_back(makeHelpEntry("new", CommandSource::Builtin, "Project Commands", "Create a new project"));

    auto result = renderer.renderGlobal(entries);

    EXPECT_NE(result.find("Build Commands:"), std::string::npos);
    EXPECT_NE(result.find("Project Commands:"), std::string::npos);

    auto buildCommandsPos = result.find("Build Commands:");
    auto projectCommandsPos = result.find("Project Commands:");
    auto buildPos = result.find("build");
    auto runPos = result.find("run");
    auto newPos = result.find("new");

    EXPECT_GT(buildPos, buildCommandsPos);
    EXPECT_GT(runPos, buildCommandsPos);
    EXPECT_LT(buildPos, projectCommandsPos);
    EXPECT_LT(runPos, projectCommandsPos);
    EXPECT_GT(newPos, projectCommandsPos);
}

/**
 * Verify column alignment across command names of different lengths.
 */
TEST(DefaultHelpRendererTest, RenderGlobal_AlignsColumns)
{
    DefaultHelpRenderer renderer;
    std::vector<HelpEntry> entries;
    entries.push_back(makeHelpEntry("build", CommandSource::Builtin, "", "Build the project"));
    entries.push_back(makeHelpEntry("b", CommandSource::Builtin, "", "Short name command"));

    auto result = renderer.renderGlobal(entries);

    auto extractLine = [](const std::string& text, const std::string& linePrefix) -> std::string {
        auto pos = text.find(linePrefix);
        if (pos == std::string::npos) {
            return {};
        }
        auto end = text.find('\n', pos);
        return text.substr(pos, end - pos);
    };

    auto buildLine = extractLine(result, "    build");
    auto bLine = extractLine(result, "    b ");

    ASSERT_FALSE(buildLine.empty());
    ASSERT_FALSE(bLine.empty());

    auto buildDescPos = buildLine.find("Build the project");
    auto bDescPos = bLine.find("Short name command");
    EXPECT_NE(buildDescPos, std::string::npos);
    EXPECT_NE(bDescPos, std::string::npos);
    EXPECT_EQ(buildDescPos, bDescPos);
}

/**
 * Empty entries should still produce the USAGE header and footer.
 */
TEST(DefaultHelpRendererTest, RenderGlobal_EmptyEntries)
{
    DefaultHelpRenderer renderer;
    std::vector<HelpEntry> entries;

    auto result = renderer.renderGlobal(entries);

    EXPECT_NE(result.find("USAGE: scrap [OPTIONS] <COMMAND>"), std::string::npos);
    EXPECT_NE(result.find("See 'scrap help <command>' for more information."), std::string::npos);
}

/**
 * Builtin, External, and Project entries should appear in separate sections.
 */
TEST(DefaultHelpRendererTest, RenderGlobal_SeparatesBuiltinExternalProject)
{
    DefaultHelpRenderer renderer;
    std::vector<HelpEntry> entries;
    entries.push_back(makeHelpEntry("build", CommandSource::Builtin, "Build Commands", "Build the project"));
    entries.push_back(makeHelpEntry("lint", CommandSource::External, "", "Run linter"));
    entries.push_back(makeHelpEntry("deploy", CommandSource::Project, "", "Deploy project"));

    auto result = renderer.renderGlobal(entries);

    auto builtinPos = result.find("Build Commands:");
    auto externalPos = result.find("External Commands:");
    auto projectPos = result.find("Project Commands:");

    EXPECT_NE(builtinPos, std::string::npos);
    EXPECT_NE(externalPos, std::string::npos);
    EXPECT_NE(projectPos, std::string::npos);
    EXPECT_LT(builtinPos, externalPos);
    EXPECT_LT(externalPos, projectPos);
}

/**
 * Empty category should fall back to the generic "Commands:" header.
 */
TEST(DefaultHelpRendererTest, RenderGlobal_EmptyCategoryFallback)
{
    DefaultHelpRenderer renderer;
    std::vector<HelpEntry> entries;
    entries.push_back(makeHelpEntry("help", CommandSource::Builtin, "", "Display help"));

    auto result = renderer.renderGlobal(entries);

    EXPECT_NE(result.find("Commands:"), std::string::npos);
}

/**
 * External-only entries should not produce any Builtin category sections.
 */
TEST(DefaultHelpRendererTest, RenderGlobal_ExternalOnlyNoBuiltinSection)
{
    DefaultHelpRenderer renderer;
    std::vector<HelpEntry> entries;
    entries.push_back(makeHelpEntry("lint", CommandSource::External, "", "Run linter"));

    auto result = renderer.renderGlobal(entries);

    EXPECT_NE(result.find("External Commands:"), std::string::npos);
    // The only "Commands:" occurrence should be inside "External Commands:".
    auto pos = result.find("Commands:");
    ASSERT_NE(pos, std::string::npos);
    EXPECT_GT(pos, 0u);
    EXPECT_EQ(result[pos - 1], ' ');
}

/**
 * An external command is named by its filename and describes itself, so
 * what a terminal would act on in either is shown as text, and the columns
 * line up on the name as it is shown.
 */
TEST(DefaultHelpRendererTest, RenderGlobal_ShowsAnExternalNameAndDescriptionAsText)
{
    DefaultHelpRenderer renderer;
    std::vector<HelpEntry> entries;
    entries.push_back(makeHelpEntry("build", CommandSource::Builtin, "", "Build"));
    entries.push_back(makeHelpEntry("ab\x9b", CommandSource::External, "", "greets \x1b]0;pwn\x07"));

    auto result = renderer.renderGlobal(entries);

    EXPECT_EQ(result,
              "USAGE: scrap [OPTIONS] <COMMAND>\n"
              "\nCommands:\n"
              "    build     Build\n"
              "\nExternal Commands:\n"
              "    ab\\x9B    greets \\x1B]0;pwn\\x07\n"
              "\nSee 'scrap help <command>' for more information.\n");
}

/**
 * Names are padded by the columns they take on screen, not by their bytes.
 */
TEST(DefaultHelpRendererTest, RenderGlobal_LinesUpNamesWithWideCharacters)
{
    const std::string ideographs = "\xE6\x97\xA5\xE6\x9C\xAC";
    std::vector<HelpEntry> entries;
    entries.push_back(makeHelpEntry(ideographs, CommandSource::External, "", "first"));
    entries.push_back(makeHelpEntry("abcde", CommandSource::External, "", "second"));

    const DefaultHelpRenderer renderer;
    const std::string result = renderer.renderGlobal(entries);

    EXPECT_NE(result.find("    " + ideographs + "     first\n    abcde    second\n"), std::string::npos) << result;
}

/**
 * A command's own help shows the words that name it and its description as
 * text.
 */
TEST(DefaultHelpRendererTest, RenderCommand_ShowsThePathAndDescriptionAsText)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "ab\x9b";
    spec.description = "greets \x1b]0;pwn\x07";

    auto result = renderer.renderCommand("ab\x9b", spec);

    EXPECT_EQ(result, "USAGE: scrap ab\\x9B\n\ngreets \\x1B]0;pwn\\x07\n");
}

/**
 * Every column lines up on the names as they are shown, so a name that grows
 * when escaped widens its column instead of running past it.
 */
TEST(DefaultHelpRendererTest, RenderCommand_LinesUpOnTheNamesAsShown)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "x";

    CommandSpec sub1;
    sub1.name = "a\x01";
    sub1.description = "First";
    CommandSpec sub2;
    sub2.name = "bc";
    sub2.description = "Second";
    spec.subcommands = { sub1, sub2 };

    OptionDef opt1;
    opt1.longName = "a\\b";
    opt1.description = "First";
    OptionDef opt2;
    opt2.longName = "cdef";
    opt2.description = "Second";
    spec.options.named = { opt1, opt2 };

    auto result = renderer.renderCommand("x", spec);

    EXPECT_EQ(result,
              "USAGE: scrap x [OPTIONS] <COMMAND>\n"
              "\nSUBCOMMANDS:\n"
              "    a\\x01    First\n"
              "    bc       Second\n"
              "\nOPTIONS:\n"
              "    --a\\x5Cb    First\n"
              "    --cdef      Second\n");
}

/**
 * An option that takes a value names it after the option, and the column
 * widens to fit; a flag shows no value.
 */
TEST(DefaultHelpRendererTest, RenderCommand_NamesTheValueAnOptionTakes)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "x";

    OptionDef flag;
    flag.longName = "release";
    flag.description = "Flag";
    OptionDef valued;
    valued.longName = "jobs";
    valued.shortName = 'j';
    valued.type = OptionValueType::PositiveInt64;
    valued.description = "Valued";
    valued.valueName = "n";
    spec.options.named = { flag, valued };

    auto result = renderer.renderCommand("x", spec);

    EXPECT_EQ(result,
              "USAGE: scrap x [OPTIONS]\n"
              "\nOPTIONS:\n"
              "    --release         Flag\n"
              "    -j, --jobs <n>    Valued\n");
}

/**
 * renderCommand should list subcommands.
 */
TEST(DefaultHelpRendererTest, RenderCommand_WithSubcommands)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "toolchain";
    spec.description = "Manage toolchains";

    CommandSpec sub1;
    sub1.name = "install";
    sub1.description = "Install a toolchain";

    CommandSpec sub2;
    sub2.name = "list";
    sub2.description = "List available toolchains";

    spec.subcommands = { sub1, sub2 };

    auto result = renderer.renderCommand(spec.name, spec);

    EXPECT_NE(result.find("USAGE: scrap toolchain"), std::string::npos);
    EXPECT_NE(result.find("<COMMAND>"), std::string::npos);
    EXPECT_NE(result.find("SUBCOMMANDS:"), std::string::npos);
    EXPECT_NE(result.find("install"), std::string::npos);
    EXPECT_NE(result.find("Install a toolchain"), std::string::npos);
}

/**
 * renderCommand should list options with short and long names.
 */
TEST(DefaultHelpRendererTest, RenderCommand_WithOptions)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "build";
    spec.description = "Build the project";

    OptionDef opt;
    opt.longName = "release";
    opt.shortName = 'r';
    opt.type = OptionValueType::Bool;
    opt.description = "Build in release mode";
    spec.options.named.push_back(opt);

    OptionDef opt2;
    opt2.longName = "jobs";
    opt2.shortName = 'j';
    opt2.type = OptionValueType::Int64;
    opt2.description = "Number of parallel jobs";
    spec.options.named.push_back(opt2);

    auto result = renderer.renderCommand(spec.name, spec);

    EXPECT_NE(result.find("USAGE: scrap build [OPTIONS]"), std::string::npos);
    EXPECT_NE(result.find("OPTIONS:"), std::string::npos);
    EXPECT_NE(result.find("-r, --release"), std::string::npos);
    EXPECT_NE(result.find("-j, --jobs"), std::string::npos);
}

/**
 * Positional arguments should appear in the USAGE line.
 */
TEST(DefaultHelpRendererTest, RenderCommand_WithPositionalsInUsage)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "new";
    spec.description = "Create a new project";

    spec.options.positional.push_back(PositionalDef{ .name = "name", .description = "Project name", .required = true });
    spec.options.positional.push_back(PositionalDef{ .name = "path", .description = "Output path", .required = false });

    auto result = renderer.renderCommand(spec.name, spec);

    EXPECT_NE(result.find("USAGE: scrap new <name> [path]"), std::string::npos);
}

/**
 * A repeating positional is marked in the USAGE line.
 */
TEST(DefaultHelpRendererTest, RenderCommand_MarksARepeatingPositional)
{
    DefaultHelpRenderer renderer;
    CommandSpec optional;
    optional.name = "help";
    optional.options.positional.push_back(PositionalDef{ .name = "command", .description = "", .required = false, .repeats = true });
    CommandSpec required;
    required.name = "add";
    required.options.positional.push_back(PositionalDef{ .name = "file", .description = "", .required = true, .repeats = true });

    EXPECT_EQ(renderer.renderCommand(optional.name, optional), "USAGE: scrap help [command]...\n");
    EXPECT_EQ(renderer.renderCommand(required.name, required), "USAGE: scrap add <file>...\n");
}

/**
 * Command with no options should not show [OPTIONS] or OPTIONS section.
 */
TEST(DefaultHelpRendererTest, RenderCommand_NoOptionsOmitsSection)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "clean";
    spec.description = "Clean build artifacts";

    auto result = renderer.renderCommand(spec.name, spec);

    EXPECT_NE(result.find("USAGE: scrap clean"), std::string::npos);
    EXPECT_EQ(result.find("[OPTIONS]"), std::string::npos);
    EXPECT_EQ(result.find("OPTIONS:"), std::string::npos);
}

/**
 * A command that takes arguments after "--" shows them last in its usage.
 */
TEST(DefaultHelpRendererTest, RenderCommand_ShowsArgumentsAfterTheSeparator)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "run";
    spec.options.positional.push_back(PositionalDef{ .name = "path", .description = "", .required = false });
    spec.options.trailing = TrailingDef{ .name = "args", .description = "" };

    auto result = renderer.renderCommand(spec.name, spec);

    EXPECT_NE(result.find("USAGE: scrap run [path] [-- <args>...]\n"), std::string::npos) << result;
}

/**
 * Both subcommands and options should be shown when present.
 */
TEST(DefaultHelpRendererTest, RenderCommand_WithSubcommandsAndOptions)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "toolchain";
    spec.description = "Manage toolchains";

    CommandSpec sub;
    sub.name = "install";
    sub.description = "Install a toolchain";
    spec.subcommands = { sub };

    OptionDef opt;
    opt.longName = "verbose";
    opt.shortName = 'v';
    opt.type = OptionValueType::Bool;
    opt.description = "Verbose output";
    spec.options.named.push_back(opt);

    auto result = renderer.renderCommand(spec.name, spec);

    EXPECT_NE(result.find("SUBCOMMANDS:"), std::string::npos);
    EXPECT_NE(result.find("OPTIONS:"), std::string::npos);
    EXPECT_NE(result.find("[OPTIONS]"), std::string::npos);
    EXPECT_NE(result.find("<COMMAND>"), std::string::npos);
}

/**
 * Empty description should not produce a description paragraph.
 */
TEST(DefaultHelpRendererTest, RenderCommand_EmptyDescription)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "clean";

    auto result = renderer.renderCommand(spec.name, spec);

    EXPECT_NE(result.find("USAGE: scrap clean"), std::string::npos);
    EXPECT_EQ(result.find("\n\n"), std::string::npos);
}

/**
 * A nested command is written in the USAGE line by its whole path.
 */
TEST(DefaultHelpRendererTest, RenderCommand_WritesThePathInUsage)
{
    DefaultHelpRenderer renderer;
    CommandSpec spec;
    spec.name = "list";
    spec.description = "Display the toolchains to choose from";

    auto result = renderer.renderCommand("toolchain list", spec);

    EXPECT_EQ(result, "USAGE: scrap toolchain list\n\nDisplay the toolchains to choose from\n");
}
