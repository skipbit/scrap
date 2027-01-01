#include "command/MetadataProtocolDescriber.h"

#include "support/Fifo.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace scrap::Command;

namespace {

/**
 * Timeout used by tests that expect a fast, successful (or cleanly failed)
 * probe. Short enough to keep the suite fast, long enough to never be
 * mistaken for the deliberately short timeout used by the Timeout test.
 */
constexpr std::chrono::milliseconds FastTimeout{ 2000 };

}  // namespace

/**
 * Test fixture providing a temp directory for describer tests.
 */
class MetadataProtocolDescriberTest : public ::testing::Test {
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
        _tempDir = std::filesystem::temp_directory_path() / (std::string("scrap_describer_test_") + info->name());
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
    std::filesystem::path createExecutable(const std::string& name, const std::string& body)
    {
        auto path = _tempDir / name;
        std::ofstream(path) << "#!/bin/sh\n"
                            << body << "\n";
        std::filesystem::permissions(path, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
        return path;
    }

    std::filesystem::path _tempDir;
};

/**
 * Verify that a description is taken from --scrap-metadata output.
 */
TEST_F(MetadataProtocolDescriberTest, MetadataViaProtocol)
{
    auto script = createExecutable("scrap-x", R"(if [ "$1" = "--scrap-metadata" ]; then
  echo "Hello desc"
  exit 0
fi
exit 1)");

    MetadataProtocolDescriber describer(FastTimeout);
    auto result = describer.describe(script);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, "Hello desc");
}

/**
 * Verify that --help output is used when --scrap-metadata fails.
 */
TEST_F(MetadataProtocolDescriberTest, FallbackToHelp)
{
    auto script = createExecutable("scrap-x", R"(if [ "$1" = "--scrap-metadata" ]; then
  exit 1
fi
if [ "$1" = "--help" ]; then
  echo "Help line"
  exit 0
fi
exit 1)");

    MetadataProtocolDescriber describer(FastTimeout);
    auto result = describer.describe(script);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, "Help line");
}

/**
 * Verify that failure of both --scrap-metadata and --help gives no description.
 */
TEST_F(MetadataProtocolDescriberTest, BothFailGiveNoDescription)
{
    auto script = createExecutable("scrap-x", "exit 1");

    MetadataProtocolDescriber describer(FastTimeout);
    auto result = describer.describe(script);

    EXPECT_FALSE(result.has_value());
}

/**
 * Verify that a hung child is killed once the injected timeout passes and
 * describe() fails. The child waits on a FIFO nothing writes to, so only the
 * timeout can end it, and describe() returning shows it was killed and reaped.
 * A child whose wait ended early would succeed, so only the kill fails it.
 */
TEST_F(MetadataProtocolDescriberTest, Timeout)
{
    scrap::TestSupport::makeFifoNobodyWrites(_tempDir);
    auto script = createExecutable("scrap-x", R"(echo "Hello desc"; read line < "$(dirname "$0")/never"; exit 0)");

    constexpr std::chrono::milliseconds shortTimeout{ 200 };
    MetadataProtocolDescriber describer(shortTimeout);

    auto result = describer.describe(script);

    EXPECT_FALSE(result.has_value());
}

/**
 * Verify that a child which emits more than the capture cap and then hangs
 * is still killed and reaped promptly. Regression for a bug where the kill
 * was gated on "the drain timed out", so hitting the capture cap (a
 * distinct stop reason) skipped the kill and waitpid() blocked for the
 * child's full lifetime.
 */
TEST_F(MetadataProtocolDescriberTest, CapThenHang)
{
    // MaxCaptureBytes is 64 * 1024; 70000 bytes safely exceeds it for both
    // probe attempts.
    scrap::TestSupport::makeFifoNobodyWrites(_tempDir);
    auto script = createExecutable("scrap-x", R"(case "$1" in
  --scrap-metadata|--help) yes x | head -c 70000; read line < "$(dirname "$0")/never"; exit 0 ;;
esac
exit 1)");

    constexpr std::chrono::milliseconds shortTimeout{ 200 };
    MetadataProtocolDescriber describer(shortTimeout);

    // The child waits on a FIFO nothing writes to, so describe() returns only
    // when the child is killed and reaped; had the wait ended early, the
    // child would succeed.
    auto result = describer.describe(script);

    EXPECT_FALSE(result.has_value());
}

/**
 * Verify that a child which closes stdout (EOF) but keeps running is still
 * killed and reaped promptly. Regression for a bug where the kill was
 * gated on "the drain timed out"; plain EOF is a distinct stop reason that
 * also skipped the kill, so a child that closes stdout and then keeps
 * running could hang waitpid() indefinitely - the security-flagged variant
 * (a bad `scrap-*` plugin can be probed on every `scrap --help`).
 */
TEST_F(MetadataProtocolDescriberTest, ClosesStdoutThenHang)
{
    scrap::TestSupport::makeFifoNobodyWrites(_tempDir);
    auto script = createExecutable("scrap-x", R"(echo "Hello desc"; exec 1>&-; read line < "$(dirname "$0")/never"; exit 0)");

    constexpr std::chrono::milliseconds shortTimeout{ 200 };
    MetadataProtocolDescriber describer(shortTimeout);

    // EOF is observed at once, but the child keeps waiting on a FIFO nothing
    // writes to, so describe() returns only when the child is killed and reaped;
    // had the wait ended early, the child would succeed.
    auto result = describer.describe(script);

    EXPECT_FALSE(result.has_value());
}

/**
 * Verify that a valid child which closes stdout, does a bit of brief work,
 * and then exits 0 is NOT force-failed. Regression for a bug where the
 * reap unconditionally SIGKILLed the process group right after the drain
 * saw EOF: EOF only proves stdout's write end is closed, not that the
 * child has exited, so a still-alive-but-about-to-exit child raced the
 * kill and its already-captured (valid) output was discarded in favor of
 * a bogus killed/WIFSIGNALED status.
 */
TEST_F(MetadataProtocolDescriberTest, ValidCommandClosingStdoutEarly)
{
    auto script = createExecutable("scrap-x", R"(if [ "$1" = "--scrap-metadata" ]; then
  echo "early-close-desc"
  exec 1>&-
  sleep 0.1
  exit 0
fi
exit 1)");

    MetadataProtocolDescriber describer(FastTimeout);
    auto result = describer.describe(script);

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, "early-close-desc");
}

/**
 * Verify that a missing or non-executable path fails cleanly (no crash).
 */
TEST_F(MetadataProtocolDescriberTest, NonExecutableOrMissing)
{
    MetadataProtocolDescriber describer(FastTimeout);

    auto missingResult = describer.describe(_tempDir / "does-not-exist");
    EXPECT_FALSE(missingResult.has_value());

    auto nonExecPath = _tempDir / "scrap-not-exec";
    std::ofstream(nonExecPath) << "#!/bin/sh\necho unreachable\n";
    auto nonExecResult = describer.describe(nonExecPath);
    EXPECT_FALSE(nonExecResult.has_value());
}

/**
 * Verify that exit-0-but-empty output from both attempts gives no description.
 */
TEST_F(MetadataProtocolDescriberTest, EmptyOutput)
{
    auto script = createExecutable("scrap-x", R"(if [ "$1" = "--scrap-metadata" ]; then
  exit 0
fi
exit 1)");

    MetadataProtocolDescriber describer(FastTimeout);
    auto result = describer.describe(script);

    EXPECT_FALSE(result.has_value());
}
