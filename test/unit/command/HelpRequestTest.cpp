#include "command/HelpRequest.h"

#include "command/CommandCatalog.h"
#include "command/CommandEntry.h"
#include "command/CommandHandler.h"
#include "command/CommandSource.h"
#include "command/CommandSpec.h"
#include "command/HelpRenderer.h"
#include "command/InvocationContext.h"
#include "command/ParsedOptions.h"
#include "command/RuntimeEnvironment.h"

#include <gtest/gtest.h>

#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace scrap::Command;

namespace {

/**
 * Renderer that keeps what it was given to render.
 */
class RecordingRenderer : public HelpRenderer {
public:
    std::string renderGlobal(std::span<const HelpEntry> entries) const override
    {
        listed.assign(entries.begin(), entries.end());
        return {};
    }

    std::string renderCommand([[maybe_unused]] std::string_view path, const CommandSpec& spec) const override
    {
        shown.push_back(spec);
        return {};
    }

    mutable std::vector<HelpEntry> listed;
    mutable std::vector<CommandSpec> shown;
};

/**
 * An entry whose spec holds its description.
 */
CommandEntry describedEntry(const std::string& name, const std::string& description)
{
    CommandEntry entry;
    entry.spec.name = name;
    entry.spec.description = description;
    return entry;
}

/**
 * The names of the commands asked, which may be asked on several threads.
 */
class Asked {
public:
    void add(const std::string& name)
    {
        const std::scoped_lock lock{ _mutex };
        _names.insert(name);
    }

    std::multiset<std::string> names() const
    {
        const std::scoped_lock lock{ _mutex };
        return _names;
    }

private:
    mutable std::mutex _mutex;
    std::multiset<std::string> _names;
};

/// What the external commands were run with: the name of each and its arguments.
using Runs = std::vector<std::vector<std::string>>;

/// How an external command of the fixture ends.
constexpr int ExternalExitCode = 7;

/**
 * Handler that adds what it is run with to the runs it is given.
 */
class RecordingHandler : public CommandHandler {
public:
    RecordingHandler(std::string name, Runs& runs)
        : _name(std::move(name))
        , _runs(&runs)
    {
    }

    int execute(const InvocationContext& ctx) override
    {
        std::vector<std::string> run{ _name };
        run.insert(run.end(), ctx.options.trailing.begin(), ctx.options.trailing.end());
        _runs->push_back(std::move(run));
        return ExternalExitCode;
    }

private:
    std::string _name;
    Runs* _runs;
};

/**
 * An external entry that is asked for its description and adds its name to
 * @p asked each time, and that adds to @p runs when it is run.
 */
CommandEntry externalEntry(const std::string& name, Asked& asked, Runs& runs)
{
    CommandEntry entry;
    entry.spec.name = name;
    entry.source = CommandSource::External;
    entry.askDescription = [name, &asked] {
        asked.add(name);
        return "asked of " + name;
    };
    entry.createHandler = [name, &runs](const ParsedOptions&) {
        return std::make_unique<RecordingHandler>(name, runs);
    };
    return entry;
}

/**
 * Fixture with a built-in group and two external commands to ask.
 */
class HelpRequestTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        CommandEntry toolchain = describedEntry("toolchain", "Manage toolchains");
        toolchain.subcommands.push_back(describedEntry("install", "Install one"));
        std::vector<CommandEntry> entries;
        entries.push_back(std::move(toolchain));
        entries.push_back(externalEntry("greet", _asked, _runs));
        entries.push_back(externalEntry("wave", _asked, _runs));
        _catalog.addEntries(std::move(entries));
    }

    int show(const std::vector<std::string>& target)
    {
        return showHelp(_renderer, _catalog, RuntimeEnvironment{}, target);
    }

    Asked _asked;
    Runs _runs;
    CommandCatalog _catalog;
    RecordingRenderer _renderer;
};

}  // namespace

TEST_F(HelpRequestTest, GlobalHelpListsEachCommandWithItsSourceAndSubcommands)
{
    EXPECT_EQ(show({}), 0);

    ASSERT_EQ(_renderer.listed.size(), 3);
    EXPECT_EQ(_renderer.listed[0].spec.name, "toolchain");
    EXPECT_EQ(_renderer.listed[0].spec.description, "Manage toolchains");
    EXPECT_EQ(_renderer.listed[0].source, CommandSource::Builtin);
    ASSERT_EQ(_renderer.listed[0].spec.subcommands.size(), 1);
    EXPECT_EQ(_renderer.listed[0].spec.subcommands[0].name, "install");
    EXPECT_EQ(_renderer.listed[1].spec.name, "greet");
    EXPECT_EQ(_renderer.listed[1].source, CommandSource::External);
}

TEST_F(HelpRequestTest, GlobalHelpAsksEachCommandOnce)
{
    EXPECT_EQ(show({}), 0);

    EXPECT_EQ(_asked.names(), (std::multiset<std::string>{ "greet", "wave" }));
    ASSERT_EQ(_renderer.listed.size(), 3);
    EXPECT_EQ(_renderer.listed[1].spec.description, "asked of greet");
    EXPECT_EQ(_renderer.listed[2].spec.description, "asked of wave");
}

TEST_F(HelpRequestTest, AnExternalCommandIsRunForItsHelp)
{
    EXPECT_EQ(show({ "greet" }), ExternalExitCode);
    EXPECT_EQ(show({ "greet", "all", "twice" }), ExternalExitCode);

    EXPECT_EQ(_runs, (Runs{ { "greet", "--help" }, { "greet", "all", "twice", "--help" } }));
    EXPECT_TRUE(_asked.names().empty());
    EXPECT_TRUE(_renderer.shown.empty());
}

TEST_F(HelpRequestTest, HelpOfADescribedCommandAsksNone)
{
    EXPECT_EQ(show({ "toolchain" }), 0);

    EXPECT_TRUE(_asked.names().empty());
    ASSERT_EQ(_renderer.shown.size(), 1);
    EXPECT_EQ(_renderer.shown[0].description, "Manage toolchains");
}

TEST_F(HelpRequestTest, AnUnknownCommandAsksNone)
{
    EXPECT_EQ(show({ "toolchain", "greet" }), 2);

    EXPECT_TRUE(_asked.names().empty());
}
