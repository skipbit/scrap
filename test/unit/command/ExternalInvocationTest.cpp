#include "command/ExternalInvocation.h"

#include "command/CommandCatalog.h"
#include "command/CommandEntry.h"
#include "command/CommandSource.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

using namespace scrap::Command;

namespace {

CommandEntry entryOf(const std::string& name, CommandSource source)
{
    CommandEntry entry;
    entry.spec.name = name;
    entry.source = source;
    return entry;
}

/**
 * A catalog with the built-in command "build" and the external one "greet".
 */
CommandCatalog catalogWithGreet()
{
    std::vector<CommandEntry> entries;
    entries.push_back(entryOf("build", CommandSource::Builtin));
    entries.push_back(entryOf("greet", CommandSource::External));
    CommandCatalog catalog;
    catalog.addEntries(std::move(entries));
    return catalog;
}

}  // namespace

TEST(ExternalInvocationTest, EveryWordAfterTheNameIsAnArgument)
{
    const auto invocation = externalInvocation(catalogWithGreet(), std::vector<std::string>{ "greet", "build", "--help", "--", "-V", "" });

    ASSERT_TRUE(invocation.has_value());
    EXPECT_EQ(invocation->commandPath, std::vector<std::string>{ "greet" });
    EXPECT_EQ(invocation->options.trailing, (std::vector<std::string>{ "build", "--help", "--", "-V", "" }));
}

TEST(ExternalInvocationTest, OnlyTheFirstWordNamesTheCommand)
{
    const CommandCatalog catalog = catalogWithGreet();
    const std::vector<std::vector<std::string>> commandLines{ {}, { "build" }, { "build", "greet" }, { "--help", "greet" }, { "unknown" } };

    for (const auto& words : commandLines) {
        EXPECT_FALSE(externalInvocation(catalog, words).has_value()) << ::testing::PrintToString(words);
    }
}
