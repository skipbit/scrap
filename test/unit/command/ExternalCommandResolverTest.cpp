#include "command/ExternalCommandResolver.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace scrap::Command;

namespace {

/**
 * Describer that describes a command by its filename and records what it was
 * asked about.
 */
class RecordingDescriber : public ExternalCommandDescriber {
public:
    explicit RecordingDescriber(std::vector<std::filesystem::path>& asked)
        : _asked(&asked)
    {
    }

    std::optional<std::string> describe(const std::filesystem::path& executable) override
    {
        _asked->push_back(executable);
        return "Describes " + executable.filename().string();
    }

private:
    std::vector<std::filesystem::path>* _asked;
};

/**
 * Describer that gets no description from any command.
 */
class FailingDescriber : public ExternalCommandDescriber {
public:
    std::optional<std::string> describe([[maybe_unused]] const std::filesystem::path& executable) override
    {
        return std::nullopt;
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
 * Test fixture providing a temp directory for external command tests.
 */
class ExternalCommandResolverTest : public ::testing::Test {
protected:
    /**
     * Create a per-test temp directory.
     *
     * Each test case runs as its own ctest entry and ctest may run them
     * in parallel, so the directory name must be unique per test case.
     */
    void SetUp() override
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        _tempDir = std::filesystem::temp_directory_path() / (std::string("scrap_resolver_test_") + info->name());
        std::filesystem::remove_all(_tempDir);
        std::filesystem::create_directories(_tempDir);
    }

    /**
     * Clean up the temp directory.
     */
    void TearDown() override
    {
        std::filesystem::remove_all(_tempDir);
    }

    /**
     * Create a shell script with execute permission.
     */
    void createExecutable(const std::string& name)
    {
        auto path = _tempDir / name;
        std::ofstream(path) << "#!/bin/sh\necho hello\n";
        std::filesystem::permissions(path, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
    }

    /**
     * Create a regular file without execute permission.
     */
    void createNonExecutable(const std::string& name)
    {
        auto path = _tempDir / name;
        std::ofstream(path) << "not executable";
    }

    std::filesystem::path _tempDir;
    std::vector<std::filesystem::path> _asked;  ///< The commands asked for a description.
};

/**
 * Verify that scrap-* executables are discovered on PATH.
 */
TEST_F(ExternalCommandResolverTest, FindsScrapPrefixedExecutables)
{
    createExecutable("scrap-lint");
    createExecutable("scrap-fmt");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.systemSearchPaths = { _tempDir };
    auto entries = resolver.resolve(env);

    EXPECT_EQ(entries.size(), 2);
    EXPECT_NE(findByName(entries, "lint"), nullptr);
    EXPECT_NE(findByName(entries, "fmt"), nullptr);
}

/**
 * Verify that files not starting with scrap- are ignored.
 */
TEST_F(ExternalCommandResolverTest, SkipsNonScrapFiles)
{
    createExecutable("scrap-lint");
    createExecutable("other-tool");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.systemSearchPaths = { _tempDir };
    auto entries = resolver.resolve(env);

    EXPECT_EQ(entries.size(), 1);
    EXPECT_NE(findByName(entries, "lint"), nullptr);
}

/**
 * Verify that non-executable scrap-* files are ignored.
 */
TEST_F(ExternalCommandResolverTest, SkipsNonExecutables)
{
    createNonExecutable("scrap-lint");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.systemSearchPaths = { _tempDir };
    auto entries = resolver.resolve(env);

    EXPECT_TRUE(entries.empty());
}

/**
 * Verify that an environment naming no directory produces no entries.
 */
TEST_F(ExternalCommandResolverTest, NoDirectoryReturnsEmpty)
{
    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);

    EXPECT_TRUE(entries.empty());
}

/**
 * Verify that of the commands with the same name, the one beside scrap comes
 * ahead of the one below SCRAP_HOME, and that one ahead of the one on PATH.
 */
TEST_F(ExternalCommandResolverTest, TakesTheFirstOfTheSameName)
{
    std::filesystem::create_directories(_tempDir / "beside");
    std::filesystem::create_directories(_tempDir / "home" / "bin");
    std::filesystem::create_directories(_tempDir / "path");
    createExecutable("path/scrap-lint");
    createExecutable("home/bin/scrap-lint");
    createExecutable("beside/scrap-lint");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.executableDirectory = _tempDir / "beside";
    env.scrapHome = _tempDir / "home";
    env.systemSearchPaths = { _tempDir / "path" };
    for (const char* expected : { "beside", "home/bin", "path" }) {
        auto entries = resolver.resolve(env);

        ASSERT_EQ(entries.size(), 1) << expected;
        EXPECT_EQ(entries[0].location, _tempDir / expected / "scrap-lint");
        std::filesystem::remove(_tempDir / expected / "scrap-lint");
    }
    EXPECT_TRUE(resolver.resolve(env).empty());
}

/**
 * Verify that a directory below SCRAP_HOME that PATH lists too, however it is
 * spelled there, is scanned once.
 */
TEST_F(ExternalCommandResolverTest, ScansScrapHomeBinOnceWhenPathListsIt)
{
    std::filesystem::create_directories(_tempDir / "home" / "bin");
    createExecutable("home/bin/scrap-lint");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.scrapHome = _tempDir / "home";
    env.systemSearchPaths = { _tempDir / "home" / "bin", _tempDir / "home" / "bin/", _tempDir / "home" / "." / "bin" };
    auto entries = resolver.resolve(env);

    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries[0].location, _tempDir / "home" / "bin" / "scrap-lint");
}

/**
 * Verify that a directory PATH lists twice is scanned once.
 */
TEST_F(ExternalCommandResolverTest, ScansADirectoryPathListsTwiceOnce)
{
    createExecutable("scrap-lint");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.systemSearchPaths = { _tempDir, _tempDir / "" };
    auto entries = resolver.resolve(env);

    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries[0].location, _tempDir / "scrap-lint");
}

/**
 * Verify that without SCRAP_HOME nothing is scanned beside PATH, not even a
 * bin directory below the working directory.
 */
TEST_F(ExternalCommandResolverTest, ScansNoBinBesidePathWhenScrapHomeIsUnset)
{
    std::filesystem::create_directories(_tempDir / "bin");
    createExecutable("bin/scrap-lint");
    const std::filesystem::path previous = std::filesystem::current_path();
    std::filesystem::current_path(_tempDir);

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    auto entries = resolver.resolve(env);
    std::filesystem::current_path(previous);

    EXPECT_TRUE(entries.empty());
}

/**
 * Verify that a SCRAP_HOME without a bin directory is passed over and PATH
 * is still scanned.
 */
TEST_F(ExternalCommandResolverTest, PassesOverScrapHomeWithoutBin)
{
    std::filesystem::create_directories(_tempDir / "home");
    std::filesystem::create_directories(_tempDir / "path");
    createExecutable("path/scrap-lint");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.scrapHome = _tempDir / "home";
    env.systemSearchPaths = { _tempDir / "path" };
    auto entries = resolver.resolve(env);

    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries[0].location, _tempDir / "path" / "scrap-lint");
}

/**
 * Verify that discovered entries have External source.
 */
TEST_F(ExternalCommandResolverTest, EntriesHaveExternalSource)
{
    createExecutable("scrap-lint");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.systemSearchPaths = { _tempDir };
    auto entries = resolver.resolve(env);

    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries[0].source, CommandSource::External);
}

/**
 * Verify that each entry keeps the path it was found at.
 */
TEST_F(ExternalCommandResolverTest, EntriesKeepWhereTheyWereFound)
{
    createExecutable("scrap-lint");

    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.systemSearchPaths = { _tempDir };
    auto entries = resolver.resolve(env);

    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries[0].location, _tempDir / "scrap-lint");
}

/**
 * Verify that finding the commands asks none of them, and that an entry then
 * asks the command it was found as, alone.
 */
TEST_F(ExternalCommandResolverTest, AsksACommandOnlyWhenItsEntryIsAsked)
{
    createExecutable("scrap-lint");
    createExecutable("scrap-fmt");
    ExternalCommandResolver resolver(std::make_unique<RecordingDescriber>(_asked));

    RuntimeEnvironment env;
    env.systemSearchPaths = { _tempDir };
    auto entries = resolver.resolve(env);

    EXPECT_TRUE(_asked.empty());
    const CommandEntry* lint = findByName(entries, "lint");
    ASSERT_NE(lint, nullptr);
    ASSERT_TRUE(lint->askDescription);
    EXPECT_EQ(lint->askDescription(), "Describes scrap-lint");
    EXPECT_EQ(_asked, std::vector<std::filesystem::path>{ _tempDir / "scrap-lint" });
}

/**
 * Verify that a command that gives no description has an empty one.
 */
TEST_F(ExternalCommandResolverTest, ACommandGivingNoDescriptionHasAnEmptyOne)
{
    createExecutable("scrap-lint");
    ExternalCommandResolver resolver(std::make_unique<FailingDescriber>());

    RuntimeEnvironment env;
    env.systemSearchPaths = { _tempDir };
    auto entries = resolver.resolve(env);

    ASSERT_EQ(entries.size(), 1);
    ASSERT_TRUE(entries[0].askDescription);
    EXPECT_EQ(entries[0].askDescription(), "");
}
