#include "command/HelpRequest.h"

#include "command/CommandCatalog.h"
#include "command/CommandEntry.h"
#include "command/CommandSource.h"
#include "command/CommandSpec.h"
#include "command/HelpRenderer.h"

#include <gtest/gtest.h>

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

/**
 * An external entry that is asked for its description and adds its name to
 * @p asked each time.
 */
CommandEntry askedEntry(const std::string& name, Asked& asked)
{
    CommandEntry entry;
    entry.spec.name = name;
    entry.source = CommandSource::External;
    entry.askDescription = [name, &asked] {
        asked.add(name);
        return "asked of " + name;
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
        entries.push_back(askedEntry("greet", _asked));
        entries.push_back(askedEntry("wave", _asked));
        _catalog.addEntries(std::move(entries));
    }

    int show(const std::vector<std::string>& target)
    {
        return showHelp(_renderer, _catalog, target);
    }

    Asked _asked;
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

TEST_F(HelpRequestTest, CommandHelpAsksTheCommandItShows)
{
    EXPECT_EQ(show({ "greet" }), 0);

    EXPECT_EQ(_asked.names(), std::multiset<std::string>{ "greet" });
    ASSERT_EQ(_renderer.shown.size(), 1);
    EXPECT_EQ(_renderer.shown[0].description, "asked of greet");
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
    EXPECT_EQ(show({ "greet", "unknown" }), 2);

    EXPECT_TRUE(_asked.names().empty());
}
