// End-to-end tests that spawn the built `scrap` binary as a real subprocess
// and assert on its externally observable behavior (exit code, stdout,
// stderr). These are black-box tests: no headers from src/ are used here.

#include "digest/Sha256.h"
#include "support/FakeOciRegistry.h"
#include "support/GitTestRepository.h"
#include "support/HttpTestServer.h"
#include "support/StoredGz.h"
#include "support/StoredXz.h"
#include "support/TarArchiveBuilder.h"
#include "support/TempDirectory.h"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <poll.h>
#include <ranges>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <sched.h>
#endif

#ifndef SCRAP_MOLD_BINARY_PATH
#error "SCRAP_MOLD_BINARY_PATH must be defined by the build (path to the scrap-mold executable)"
#endif

#ifndef SCRAP_BINARY_PATH
#error "SCRAP_BINARY_PATH must be defined by the build (path to the scrap executable)"
#endif

namespace {

/**
 * The release triple of a version banner: the program name, a release triple,
 * and an optional parenthesised description of the build. Nothing when text
 * is not a banner.
 *
 * The check is structural on purpose. Comparing against the exact string the
 * build produced would put the same value on both sides of the assertion, so
 * no wrong derivation could fail it.
 */
std::optional<std::string> releaseInBanner(const std::string& text)
{
    static const std::regex Pattern{ R"(^scrap ([0-9]+\.[0-9]+\.[0-9]+)( \(.+\))?$)" };
    std::smatch match;
    if (! std::regex_match(text, match, Pattern)) {
        return std::nullopt;
    }
    return match[1].str();
}

bool isVersionBanner(const std::string& text)
{
    return releaseInBanner(text).has_value();
}

/**
 * How many processors a build started from here may use, found as scrap
 * finds it: the processors this thread may run on, where the system says.
 */
unsigned processorsForTheBuild()
{
#if defined(__linux__)
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    return (::sched_getaffinity(0, sizeof(allowed), &allowed) == 0) ? static_cast<unsigned>(CPU_COUNT(&allowed)) : 1;
#else
    return std::thread::hardware_concurrency();
#endif
}

/// A manifest that loads without error.
constexpr std::string_view ValidManifest = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n";

/// A manifest whose empty declaration states that the project builds nothing.
constexpr std::string_view ManifestWithoutTargets = "bin = []\n\n[package]\nname = \"app\"\nversion = \"0.1.0\"\n";

/**
 * Holds the lock of a build directory, as a scrap command that uses it does.
 */
class HeldBuildDirectory {
public:
    explicit HeldBuildDirectory(const std::filesystem::path& directory)
    {
        std::filesystem::create_directories(directory);
        _descriptor = ::open((directory / ".scrap-lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        EXPECT_EQ(::flock(_descriptor, LOCK_EX), 0) << std::strerror(errno);
    }
    HeldBuildDirectory(const HeldBuildDirectory&) = delete;
    HeldBuildDirectory& operator=(const HeldBuildDirectory&) = delete;
    HeldBuildDirectory(HeldBuildDirectory&&) = delete;
    HeldBuildDirectory& operator=(HeldBuildDirectory&&) = delete;
    ~HeldBuildDirectory()
    {
        ::close(_descriptor);
    }

private:
    int _descriptor = -1;
};

/// The source the default layout expects, which gives a project one target.
constexpr std::string_view MainSource = "int main() { return 0; }\n";

/// The digest installWorkingToolchain() records.
constexpr std::string_view DigestOfInstalled = "sha256:1111111111111111111111111111111111111111111111111111111111111111";

/// Two executables that each print their own name, and a source they share.
constexpr std::string_view TwoExecutablesManifest = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n"
                                                    "[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
                                                    "[[bin]]\nname = \"tool\"\nsrc = \"src/tool.cpp\"\n";

/// A library beside an executable that uses it.
constexpr std::string_view LibraryAndExecutableManifest = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n"
                                                          "[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
                                                          "[[lib]]\nname = \"core\"\n";

/// A program that writes the profile it was compiled for, as NDEBUG tells it.
constexpr std::string_view ProfileSource = "#include <cstdio>\n"
                                           "int main()\n"
                                           "{\n"
                                           "#ifdef NDEBUG\n"
                                           "    std::puts(\"release\");\n"
                                           "#else\n"
                                           "    std::puts(\"debug\");\n"
                                           "#endif\n"
                                           "}\n";

/**
 * Whether @p directory or one of its parents holds a scrap.toml.
 *
 * The tests that expect no project depend on the temp location not sitting
 * inside one, and skip instead of failing on a machine where it does.
 */
bool insideAProject(const std::filesystem::path& directory)
{
    std::error_code ec;
    for (std::filesystem::path current = directory;; current = current.parent_path()) {
        if (std::filesystem::is_regular_file(current / "scrap.toml", ec)) {
            return true;
        }
        if (current.parent_path() == current) {
            return false;
        }
    }
}

/**
 * Whether @p directory or one of its parents holds a .clang-tidy.
 *
 * clang-tidy reads the nearest one above a file, so the tests that expect no
 * configuration skip instead of failing on a machine where there is one.
 */
bool underAClangTidyConfiguration(const std::filesystem::path& directory)
{
    std::error_code ec;
    for (std::filesystem::path current = directory;; current = current.parent_path()) {
        if (std::filesystem::is_regular_file(current / ".clang-tidy", ec)) {
            return true;
        }
        if (current.parent_path() == current) {
            return false;
        }
    }
}

constexpr std::chrono::milliseconds HarnessTimeout{ 5000 };

/// A real compiler takes longer than the commands that only read files, and
/// longer again on a loaded machine.
constexpr std::chrono::milliseconds BuildTimeout{ 120000 };
/// A real clang-format or clang-tidy parses the sources, which takes seconds
/// on a loaded machine.
constexpr std::chrono::milliseconds RealToolTimeout{ 30000 };
constexpr std::size_t ReadChunkBytes = 4096;

/**
 * A process group for a program under test, which lasts no longer than the
 * object, or than the test program when that ends first.
 *
 * Its leader waits for the end of a pipe only the test program writes to.
 * The system closes the pipe however the test program ends, and the leader
 * then kills the group.
 */
class ProgramGroup {
public:
    ProgramGroup()
    {
        std::array<int, 2> lifeline{ -1, -1 };
        if (::pipe(lifeline.data()) != 0) {
            throw std::system_error(errno, std::generic_category(), "pipe");
        }
        for (const int end : lifeline) {
            ::fcntl(end, F_SETFD, FD_CLOEXEC);
        }
        _leader = ::fork();
        if (_leader == 0) {
            ::setpgid(0, 0);
            ::dup2(lifeline[0], STDIN_FILENO);
            ::execl("/bin/sh", "sh", "-c", "read -r line; kill -KILL 0", static_cast<char*>(nullptr));
            _exit(127);
        }
        const int error = errno;
        ::close(lifeline[0]);
        _lifeline = lifeline[1];
        if (_leader < 0) {
            ::close(_lifeline);
            throw std::system_error(error, std::generic_category(), "fork");
        }
        // Set here as well, so the group exists whichever process runs first.
        ::setpgid(_leader, _leader);
    }
    ProgramGroup(const ProgramGroup&) = delete;
    ProgramGroup& operator=(const ProgramGroup&) = delete;
    ProgramGroup(ProgramGroup&&) = delete;
    ProgramGroup& operator=(ProgramGroup&&) = delete;
    ~ProgramGroup()
    {
        stop();
        ::close(_lifeline);
        while ((::waitpid(_leader, nullptr, 0) < 0) && (errno == EINTR)) {
        }
    }

    /// Moves the calling process into the group.
    [[nodiscard]] bool join() const
    {
        return ::setpgid(0, _leader) == 0;
    }

    /// Kills every process in the group.
    void stop() const
    {
        ::killpg(_leader, SIGKILL);
    }

private:
    pid_t _leader = -1;
    int _lifeline = -1;
};

/**
 * Result of running the scrap binary once.
 */
struct ProcessOutput {
    bool exitedNormally = false;
    int exitCode = -1;
    int signal = 0;         ///< The signal that ended the process, or 0.
    bool timedOut = false;  ///< Whether the process was stopped because its time ran out.
    std::string stdoutText;
    std::string stderrText;
};

/**
 * What to report of @p command, stopped because the @p timeout it was given
 * ran out, with what it wrote until then.
 */
std::string describeTimeout(const std::vector<std::string>& command, std::chrono::milliseconds timeout, const ProcessOutput& stopped)
{
    std::string text = "stopped after " + std::to_string(timeout.count()) + " ms, before it ended:";
    for (const auto& argument : command) {
        text += " '" + argument + "'";
    }
    text += "\nstandard output until then:\n" + stopped.stdoutText;
    text += "\nstandard error until then:\n" + stopped.stderrText;
    return text;
}

/**
 * Remove leading/trailing ASCII whitespace from @p text.
 */
std::string trim(std::string_view text)
{
    std::size_t begin = 0;
    while ((begin < text.size()) && (std::isspace(static_cast<unsigned char>(text[begin])) != 0)) {
        ++begin;
    }
    std::size_t end = text.size();
    while ((end > begin) && (std::isspace(static_cast<unsigned char>(text[end - 1])) != 0)) {
        --end;
    }
    return std::string{ text.substr(begin, end - begin) };
}

/**
 * Build the child's environment: a minimal, fixed base (SCRAP_HOME, PATH,
 * LC_ALL) so external-command discovery only ever sees this test's fixture
 * directory, plus any caller-supplied "KEY=VALUE" overrides.
 */
std::vector<std::string> buildEnv(const std::filesystem::path& scrapHome, const std::vector<std::string>& overrides)
{
    std::vector<std::string> env{
        "SCRAP_HOME=" + scrapHome.string(),
        "PATH=/usr/bin:/bin",
        "LC_ALL=C",
    };

    for (const auto& entry : overrides) {
        auto eq = entry.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        auto key = entry.substr(0, eq);

        bool replaced = false;
        for (auto& existing : env) {
            auto existingEq = existing.find('=');
            if ((existingEq != std::string::npos) && (existing.compare(0, existingEq, key) == 0)) {
                existing = entry;
                replaced = true;
                break;
            }
        }
        if (! replaced) {
            env.push_back(entry);
        }
    }

    return env;
}

/**
 * Drain both @p fd1 and @p fd2 into @p out1 / @p out2 until each reaches
 * EOF or @p deadline passes. Polling both fds together avoids the deadlock
 * that reading them sequentially could cause if the child fills one pipe
 * while blocked writing to the other.
 *
 * @return true if @p deadline was reached before both fds closed.
 */
bool drainBoth(int fd1, int fd2, std::chrono::steady_clock::time_point deadline, std::string& out1, std::string& out2)
{
    std::array<char, ReadChunkBytes> buffer{};
    bool open1 = true;
    bool open2 = true;

    while (open1 || open2) {
        auto remaining = deadline - std::chrono::steady_clock::now();
        if (remaining <= std::chrono::steady_clock::duration::zero()) {
            return true;
        }
        auto remainingMs = std::chrono::ceil<std::chrono::milliseconds>(remaining).count();

        std::array<struct pollfd, 2> pfds{};
        int count = 0;
        int idx1 = -1;
        int idx2 = -1;
        if (open1) {
            idx1 = count;
            pfds[static_cast<std::size_t>(count)] = { .fd = fd1, .events = POLLIN, .revents = 0 };
            ++count;
        }
        if (open2) {
            idx2 = count;
            pfds[static_cast<std::size_t>(count)] = { .fd = fd2, .events = POLLIN, .revents = 0 };
            ++count;
        }

        int pollResult = ::poll(pfds.data(), static_cast<nfds_t>(count), static_cast<int>(remainingMs));
        if (pollResult == 0) {
            return true;
        }
        if (pollResult < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }

        // NOLINTNEXTLINE(hicpp-signed-bitwise) - POSIX poll() revents flag combination
        if ((idx1 >= 0) && ((pfds[static_cast<std::size_t>(idx1)].revents & (POLLIN | POLLHUP)) != 0)) {
            auto bytesRead = ::read(fd1, buffer.data(), buffer.size());
            if (bytesRead == 0) {
                open1 = false;
            } else if (bytesRead < 0) {
                if ((errno != EINTR) && (errno != EAGAIN)) {
                    open1 = false;
                }
            } else {
                out1.append(buffer.data(), static_cast<std::size_t>(bytesRead));
            }
        }
        // NOLINTNEXTLINE(hicpp-signed-bitwise) - POSIX poll() revents flag combination
        if ((idx2 >= 0) && ((pfds[static_cast<std::size_t>(idx2)].revents & (POLLIN | POLLHUP)) != 0)) {
            auto bytesRead = ::read(fd2, buffer.data(), buffer.size());
            if (bytesRead == 0) {
                open2 = false;
            } else if (bytesRead < 0) {
                if ((errno != EINTR) && (errno != EAGAIN)) {
                    open2 = false;
                }
            } else {
                out2.append(buffer.data(), static_cast<std::size_t>(bytesRead));
            }
        }
    }

    return false;
}

/**
 * The words of the first rule of a dependency file, its target first, split
 * on blanks with each line continuation dropped. A path holding a space is not
 * read whole.
 */
std::vector<std::string> firstRuleWords(const std::string& file)
{
    std::istringstream text(file);
    std::vector<std::string> words;
    for (std::string word; text >> word;) {
        if (word == "\\") {
            continue;
        }
        if ((! words.empty()) && word.ends_with(':')) {
            break;
        }
        words.push_back(word);
    }
    return words;
}

}  // namespace

/**
 * Fixture providing a per-test temp directory (with a bin/ subdirectory for
 * dummy external commands) and a helper to run the built scrap binary.
 */
class CliE2ETest : public ::testing::Test {
protected:
    /**
     * Create a per-test temp directory, named after the test so that one
     * left behind by a killed test can be traced back to it.
     */
    void SetUp() override
    {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        _temp.emplace(std::string("scrap_e2e_") + info->name());
        // An empty path would put the fixture's files in the working directory.
        ASSERT_FALSE(_temp->path().empty());
        _root = _temp->path();
        _temp->makeDirectory("bin");
    }

    void TearDown() override
    {
        _temp.reset();
    }

    /**
     * Write an executable dummy script named @p name into the fixture's
     * bin/ directory, with @p body as the shell script content.
     */
    void makeDummy(const std::string& name, const std::string& body) const
    {
        const auto path = _temp->writeFile("bin/" + name, "#!/bin/sh\n" + body + "\n");
        std::filesystem::permissions(path, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
    }

    /**
     * Make the named pipe "meeting" in the fixture directory. Opening it
     * waits until it is open at the other end too, so two programs that open
     * it meet there.
     */
    void makeMeetingPoint() const
    {
        ASSERT_EQ(::mkfifo((_root / "meeting").c_str(), S_IRUSR | S_IWUSR), 0) << std::strerror(errno);
    }

    /**
     * Let go of a program still waiting at the meeting point, as one is when
     * the build did not run the compilations at once and was stopped: opening
     * each end in turn, without waiting, ends the wait at the other.
     */
    void releaseMeetingPoint() const
    {
        const std::filesystem::path meeting = _root / "meeting";
        // NOLINTBEGIN(hicpp-signed-bitwise) - POSIX open() flag combination
        const int reader = ::open(meeting.c_str(), O_RDONLY | O_NONBLOCK);
        const int writer = ::open(meeting.c_str(), O_WRONLY | O_NONBLOCK);
        // NOLINTEND(hicpp-signed-bitwise)
        for (const int end : { writer, reader }) {
            if (end >= 0) {
                ::close(end);
            }
        }
    }

    /**
     * A CXX override naming a program that can be run.
     *
     * A test about something else should not depend on the host having a
     * compiler in the fixed PATH the harness gives the child.
     */
    std::string dummyCompiler() const
    {
        makeDummy("dummy-c++", "exit 0");
        return "CXX=" + (std::filesystem::canonical(_root) / "bin" / "dummy-c++").string();
    }

    /**
     * Write @p content to @p relative below the fixture directory, creating
     * parent directories.
     */
    void writeFile(const std::filesystem::path& relative, std::string_view content) const
    {
        _temp->writeFile(relative.string(), content);
    }

    /**
     * Lay out @p family @p version below the fixture's SCRAP_HOME as an
     * install would, for every host scrap is released for, so the test
     * holds wherever it runs. Its compiler is an empty file.
     */
    void installToolchain(std::string_view family, std::string_view version) const
    {
        for (const char* host : { "linux-x86_64", "linux-aarch64", "darwin-x86_64", "darwin-aarch64" }) {
            const std::string directory = "toolchains/" + std::string{ family } + "/" + std::string{ version } + "/" + host;
            _temp->writeFile(directory + "/bin/g++", "");
            _temp->writeFile(directory + "/.scrap-toolchain.toml", "compiler = \"bin/g++\"\n");
        }
    }

    /**
     * Install @p family @p version as installToolchain() does, with a
     * compiler that adds a line naming the toolchain to compilers-used and
     * its arguments, one a line, to compiler-arguments, and then runs the
     * compiler this test binary was built with, so a build with it succeeds
     * and says which toolchain it used and how. Its digest is
     * DigestOfInstalled.
     */
    void installWorkingToolchain(std::string_view family, std::string_view version) const
    {
        installToolchain(family, version);
        const std::string name = std::string{ family } + "@" + std::string{ version };
        const std::string body = "#!/bin/sh\necho '" + name + "' >> '" + (_root / "compilers-used").string() + "'\nprintf '%s\\n' \"$@\" >> '"
                                 + (_root / "compiler-arguments").string() + "'\nexec '" + SCRAP_TEST_CXX + "' \"$@\"\n";
        for (const char* host : { "linux-x86_64", "linux-aarch64", "darwin-x86_64", "darwin-aarch64" }) {
            const auto compiler = _temp->writeFile("toolchains/" + std::string{ family } + "/" + std::string{ version } + "/" + host + "/bin/g++", body);
            std::filesystem::permissions(compiler, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
        }
        recordDigest(family, version, DigestOfInstalled);
    }

    /**
     * Record @p digest as that of @p family @p version, laid out by
     * installToolchain(), for every host.
     */
    void recordDigest(std::string_view family, std::string_view version, std::string_view digest) const
    {
        for (const char* host : { "linux-x86_64", "linux-aarch64", "darwin-x86_64", "darwin-aarch64" }) {
            _temp->writeFile("toolchains/" + std::string{ family } + "/" + std::string{ version } + "/" + host + "/.scrap-toolchain.toml",
                             "compiler = 'bin/g++'\ningot-integrity = '" + std::string{ digest } + "'\n");
        }
    }

    /**
     * Record @p directory as where the runtime libraries of @p family
     * @p version, laid out by installToolchain(), are, for every host.
     */
    void recordRuntimeLibraryDirectory(std::string_view family, std::string_view version, std::string_view directory) const
    {
        for (const char* host : { "linux-x86_64", "linux-aarch64", "darwin-x86_64", "darwin-aarch64" }) {
            const std::string toolchain = "toolchains/" + std::string{ family } + "/" + std::string{ version } + "/" + host;
            _temp->writeFile(toolchain + "/" + std::string{ directory } + "/.keep", "");
            _temp->writeFile(toolchain + "/.scrap-toolchain.toml",
                             "compiler = \"bin/g++\"\nruntime-library-dirs = [\"" + std::string{ directory } + "\"]\n");
        }
    }

    /**
     * Record @p compileArgument and @p linkArgument as what @p family
     * @p version, laid out by installToolchain(), needs to compile and to
     * link, for every host.
     */
    void recordToolchainArguments(std::string_view family, std::string_view version, std::string_view compileArgument, std::string_view linkArgument) const
    {
        for (const char* host : { "linux-x86_64", "linux-aarch64", "darwin-x86_64", "darwin-aarch64" }) {
            const std::string toolchain = "toolchains/" + std::string{ family } + "/" + std::string{ version } + "/" + host;
            _temp->writeFile(toolchain + "/.scrap-toolchain.toml",
                             "compiler = 'bin/g++'\ncompile-args = ['" + std::string{ compileArgument } + "']\nlink-args = ['" + std::string{ linkArgument } + "']\n");
        }
    }

    /**
     * Record a C compiler at bin/gcc for @p family @p version, laid out by
     * installWorkingToolchain(), which runs the C compiler this test binary's
     * tree was configured with, and @p compileArgument as what the toolchain
     * needs to compile, for every host.
     */
    void recordWorkingCCompiler(std::string_view family, std::string_view version, std::string_view compileArgument) const
    {
        const std::string body = std::string{ "#!/bin/sh\nexec '" } + SCRAP_TEST_CC + "' \"$@\"\n";
        for (const char* host : { "linux-x86_64", "linux-aarch64", "darwin-x86_64", "darwin-aarch64" }) {
            const std::string toolchain = "toolchains/" + std::string{ family } + "/" + std::string{ version } + "/" + host;
            const auto compiler = _temp->writeFile(toolchain + "/bin/gcc", body);
            std::filesystem::permissions(compiler, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
            _temp->writeFile(toolchain + "/.scrap-toolchain.toml",
                             "compiler = 'bin/g++'\nc-compiler = 'bin/gcc'\ncompile-args = ['" + std::string{ compileArgument } + "']\n");
        }
    }

    /**
     * The toolchains the compilers installWorkingToolchain() lays out have
     * run as, one line each, in order.
     */
    [[nodiscard]] std::string compilersUsed() const
    {
        return readFile("compilers-used");
    }

    /**
     * The contents of @p relative below the fixture directory, empty when it
     * cannot be read.
     */
    [[nodiscard]] std::string readFile(const std::filesystem::path& relative) const
    {
        return _temp->readFile(relative);
    }

    /**
     * The compiler this test binary was built with, as a CXX override. The
     * fixed PATH the harness gives the child holds no compiler of its own,
     * and a build has to reach one the platform actually provides.
     */
    [[nodiscard]] static std::string realCompiler()
    {
        return std::string{ "CXX=" } + SCRAP_TEST_CXX;
    }

    /**
     * The environment entry that names the C compiler this test binary's
     * tree was configured with.
     */
    [[nodiscard]] static std::string realCCompiler()
    {
        return std::string{ "CC=" } + SCRAP_TEST_CC;
    }

    /**
     * Run the built scrap binary with @p args, a minimal controlled
     * environment (SCRAP_HOME=_root, plus any @p envOverrides), and the
     * given @p cwd. Captures stdout/stderr separately. The test fails when
     * scrap does not end within @p timeout.
     */
    [[nodiscard]] ProcessOutput runScrap(const std::vector<std::string>& args,
                                         const std::vector<std::string>& envOverrides,
                                         const std::filesystem::path& cwd,
                                         std::chrono::milliseconds timeout = HarnessTimeout) const
    {
        return runProgram(scrapCommand(args), envOverrides, cwd, timeout);
    }

    /**
     * Run the built scrap binary as runScrap() does, for a command that is
     * to go on until it is stopped once @p time has passed.
     */
    [[nodiscard]] ProcessOutput runScrapUntilStopped(const std::vector<std::string>& args,
                                                     const std::vector<std::string>& envOverrides,
                                                     const std::filesystem::path& cwd,
                                                     std::chrono::milliseconds time) const
    {
        return runForAtMost(time, scrapCommand(args), envOverrides, cwd);
    }

    /**
     * Run @p command, the first of which names the program, in the same
     * controlled environment the scrap binary is run in. The test fails when
     * it does not end within @p timeout.
     */
    [[nodiscard]] ProcessOutput runProgram(const std::vector<std::string>& command,
                                           const std::vector<std::string>& envOverrides,
                                           const std::filesystem::path& cwd,
                                           std::chrono::milliseconds timeout = HarnessTimeout) const
    {
        ProcessOutput result = runForAtMost(timeout, command, envOverrides, cwd);
        if (result.timedOut) {
            ADD_FAILURE() << describeTimeout(command, timeout, result);
        }
        return result;
    }

    /**
     * The command line that runs the built scrap binary with @p args.
     */
    [[nodiscard]] static std::vector<std::string> scrapCommand(const std::vector<std::string>& args)
    {
        std::vector<std::string> command{ SCRAP_BINARY_PATH };
        command.insert(command.end(), args.begin(), args.end());
        return command;
    }

    /**
     * Run @p command in the controlled environment, and stop it once
     * @p time has passed. What it started is stopped with it, but for what
     * runs in another process group.
     */
    [[nodiscard]] ProcessOutput runForAtMost(std::chrono::milliseconds time,
                                             const std::vector<std::string>& command,
                                             const std::vector<std::string>& envOverrides,
                                             const std::filesystem::path& cwd) const
    {
        const ProgramGroup group;

        std::array<int, 2> outPipe{ -1, -1 };
        std::array<int, 2> errPipe{ -1, -1 };
        if (::pipe(outPipe.data()) != 0) {
            return {};
        }
        if (::pipe(errPipe.data()) != 0) {
            ::close(outPipe[0]);
            ::close(outPipe[1]);
            return {};
        }

        std::vector<std::string> ownedArgs = command;
        std::vector<char*> argv;
        argv.reserve(ownedArgs.size() + 1);
        for (auto& arg : ownedArgs) {
            argv.push_back(arg.data());
        }
        argv.push_back(nullptr);

        auto ownedEnv = buildEnv(_root, envOverrides);
        std::vector<char*> envp;
        envp.reserve(ownedEnv.size() + 1);
        for (auto& entry : ownedEnv) {
            envp.push_back(entry.data());
        }
        envp.push_back(nullptr);

        const std::string cwdStr = cwd.string();

        pid_t childPid = ::fork();
        if (childPid < 0) {
            ::close(outPipe[0]);
            ::close(outPipe[1]);
            ::close(errPipe[0]);
            ::close(errPipe[1]);
            return {};
        }

        if (childPid == 0) {
            if (! group.join()) {
                _exit(127);
            }

            // Child: wire up stdout/stderr, isolate stdin, chdir, then exec.
            ::dup2(outPipe[1], STDOUT_FILENO);
            ::dup2(errPipe[1], STDERR_FILENO);
            ::close(outPipe[0]);
            ::close(outPipe[1]);
            ::close(errPipe[0]);
            ::close(errPipe[1]);

            int devNull = ::open("/dev/null", O_RDONLY);
            if (devNull >= 0) {
                ::dup2(devNull, STDIN_FILENO);
                ::close(devNull);
            }

            if (::chdir(cwdStr.c_str()) != 0) {
                _exit(127);
            }

            // A process a test ends with a quit leaves no core file behind.
            const rlimit noCore{ .rlim_cur = 0, .rlim_max = 0 };
            ::setrlimit(RLIMIT_CORE, &noCore);

            ::execve(argv[0], argv.data(), envp.data());
            _exit(127);  // execve() only returns on failure.
        }

        // Parent: close the write ends so EOF is observed once the child exits.
        ::close(outPipe[1]);
        ::close(errPipe[1]);

        ProcessOutput result;
        auto deadline = std::chrono::steady_clock::now() + time;
        result.timedOut = drainBoth(outPipe[0], errPipe[0], deadline, result.stdoutText, result.stderrText);
        ::close(outPipe[0]);
        ::close(errPipe[0]);

        if (result.timedOut) {
            group.stop();
        }

        int status = 0;
        pid_t waited = -1;
        do {
            waited = ::waitpid(childPid, &status, 0);
        } while ((waited < 0) && (errno == EINTR));

        if ((! result.timedOut) && (waited == childPid) && WIFEXITED(status)) {
            result.exitedNormally = true;
            result.exitCode = WEXITSTATUS(status);
        }
        if ((! result.timedOut) && (waited == childPid) && WIFSIGNALED(status)) {
            result.signal = WTERMSIG(status);
        }

        return result;
    }

    std::optional<scrap::TestSupport::TempDirectory> _temp;
    std::filesystem::path _root;
};

// --- the harness: a program that does not end by itself ------------------------

/// Starts a program that goes on, tells through the pipe "held" that it has,
/// and holds that pipe open for writing, as what it started does.
constexpr const char* StartAndGoOn = "exec 3>held; sleep 30 & echo >&3; wait";

/**
 * Whether reading a byte from @p pipe, which does not block, comes to return
 * @p expected: 1 once something is written, 0 once nothing holds the pipe
 * open for writing.
 */
bool comesToRead(int pipe, ssize_t expected)
{
    const auto deadline = std::chrono::steady_clock::now() + HarnessTimeout;
    char byte = 0;
    while (::read(pipe, &byte, 1) != expected) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
    }
    return true;
}

TEST_F(CliE2ETest, StopsWhatAProgramStartedOnceItsTimeHasPassed)
{
    ASSERT_EQ(::mkfifo((_root / "held").c_str(), 0600), 0) << std::strerror(errno);
    const int held = ::open((_root / "held").c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    ASSERT_GE(held, 0) << std::strerror(errno);

    const auto stopped = runForAtMost(std::chrono::seconds{ 1 }, { "/bin/sh", "-c", StartAndGoOn }, {}, _root);

    EXPECT_TRUE(stopped.timedOut);
    EXPECT_TRUE(comesToRead(held, 1)) << stopped.stderrText;
    EXPECT_TRUE(comesToRead(held, 0)) << "what the program started still runs";
    ::close(held);
}

/**
 * The test program may end in the middle of a run, at an interrupt or a
 * crash. A copy of it is killed here, which leaves it nothing to do about it.
 */
TEST_F(CliE2ETest, StopsWhatAProgramStartedWhenTheTestProgramIsKilled)
{
    ASSERT_EQ(::mkfifo((_root / "held").c_str(), 0600), 0) << std::strerror(errno);
    const int held = ::open((_root / "held").c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    ASSERT_GE(held, 0) << std::strerror(errno);

    const pid_t testProgram = ::fork();
    ASSERT_GE(testProgram, 0) << std::strerror(errno);
    if (testProgram == 0) {
        [[maybe_unused]] const auto unfinished = runForAtMost(BuildTimeout, { "/bin/sh", "-c", StartAndGoOn }, {}, _root);
        _exit(0);
    }
    EXPECT_TRUE(comesToRead(held, 1));
    ::kill(testProgram, SIGKILL);
    ::waitpid(testProgram, nullptr, 0);

    EXPECT_TRUE(comesToRead(held, 0)) << "what the program started still runs";
    ::close(held);
}

TEST_F(CliE2ETest, SaysThatTheTimeOfAProgramRanOut)
{
    ProcessOutput stopped;

    EXPECT_NONFATAL_FAILURE(stopped = runProgram({ "/bin/sh", "-c", "echo out; echo err >&2; sleep 30" }, {}, _root, std::chrono::seconds{ 1 }),
                            "stopped after 1000 ms, before it ended: '/bin/sh' '-c' 'echo out; echo err >&2; sleep 30'\n"
                            "standard output until then:\nout\n\n"
                            "standard error until then:\nerr\n");

    EXPECT_TRUE(stopped.timedOut);
}

// --- TS-01: builtin resolve + execute ------------------------------------------

TEST_F(CliE2ETest, BuiltinResolveExecute)
{
    auto result = runScrap({ "version" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(isVersionBanner(trim(result.stdoutText))) << "banner: " << trim(result.stdoutText);
    EXPECT_TRUE(result.stderrText.empty());
}

// --- TS-02: external command discovery -----------------------------------------

TEST_F(CliE2ETest, ExternalDiscovery)
{
    makeDummy("scrap-greet", R"(case "$1" in
  --scrap-metadata) echo "Greet people" ;;
  --help) echo "greet - Greet people" ;;
  *) echo "greet called" ;;
esac)");

    auto result = runScrap({ "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stdoutText.find("External Commands"), std::string::npos);
    EXPECT_NE(result.stdoutText.find("greet"), std::string::npos);
}

/**
 * What follows the name of an external command is its own, whatever it looks
 * like to scrap.
 */
TEST_F(CliE2ETest, ExternalCommandGetsItsArgumentsAsWritten)
{
    makeDummy("scrap-greet", "printf '[%s]' \"$@\"\necho told >&2\nexit 7");
    const std::vector<std::pair<std::vector<std::string>, std::string>> commandLines{
        { { "greet" }, "[]" },
        { { "greet", "all", "--json", "-j", "4" }, "[all][--json][-j][4]" },
        { { "greet", "--help" }, "[--help]" },
        { { "greet", "all", "-h" }, "[all][-h]" },
        { { "greet", "--version" }, "[--version]" },
        { { "greet", "--", "--help", "--" }, "[--][--help][--]" },
        { { "greet", "a b", "", "$HOME", "build.release" }, "[a b][][$HOME][build.release]" },
    };
    for (const auto& [args, expected] : commandLines) {
        const auto result = runScrap(args, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << expected;
        EXPECT_EQ(result.exitCode, 7) << expected;
        EXPECT_EQ(result.stdoutText, expected);
        EXPECT_EQ(result.stderrText, "told\n") << expected;
    }
}

/**
 * However the help of an external command is asked for, the command answers.
 */
TEST_F(CliE2ETest, ExternalCommandAnswersForItsHelp)
{
    makeDummy("scrap-greet", "printf '[%s]' \"$@\"");
    const std::vector<std::pair<std::vector<std::string>, std::string>> commandLines{
        { { "help", "greet" }, "[--help]" },
        { { "--help", "greet" }, "[--help]" },
        { { "help", "greet", "all", "twice" }, "[all][twice][--help]" },
        { { "--help", "greet", "all", "twice" }, "[all][twice][--help]" },
    };
    for (const auto& [args, expected] : commandLines) {
        const auto result = runScrap(args, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << ::testing::PrintToString(args);
        EXPECT_EQ(result.exitCode, 0) << ::testing::PrintToString(args);
        EXPECT_EQ(result.stdoutText, expected) << ::testing::PrintToString(args);
        EXPECT_TRUE(result.stderrText.empty()) << result.stderrText;
    }
}

/**
 * A request for help takes names only, so an external command is not run
 * when it comes with options, whichever way it is written.
 */
TEST_F(CliE2ETest, HelpWithOptionsRunsNoExternalCommand)
{
    makeDummy("scrap-greet", "echo ran");
    const std::vector<std::pair<std::vector<std::string>, std::string>> commandLines{
        { { "--help", "greet", "-j", "4" }, "-j" },
        { { "help", "greet", "-j", "4" }, "-j" },
        { { "--help", "greet", "all", "--", "x" }, "x" },
        { { "help", "greet", "all", "--", "x" }, "x" },
    };
    for (const auto& [args, unexpected] : commandLines) {
        const auto result = runScrap(args, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << ::testing::PrintToString(args);
        EXPECT_EQ(result.exitCode, 2) << ::testing::PrintToString(args);
        EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
        EXPECT_EQ(result.stderrText, "The following argument was not expected: " + unexpected + "\nRun 'scrap --help' for usage information.\n");
    }
}

/**
 * scrap ends by the signal that ends an external command.
 */
TEST_F(CliE2ETest, EndsByTheSignalThatEndsAnExternalCommand)
{
    makeDummy("scrap-greet", "kill -TERM $$");

    const auto result = runScrap({ "greet" }, {}, _root);

    EXPECT_FALSE(result.exitedNormally);
    EXPECT_EQ(result.signal, SIGTERM);
}

/**
 * A command beside scrap is used ahead of those of the same name elsewhere,
 * without a word about them, also when scrap is called through a link.
 */
TEST_F(CliE2ETest, UsesTheExternalCommandBesideScrap)
{
    _temp->makeDirectory("unpacked");
    _temp->makeDirectory("links");
    std::filesystem::copy_file(SCRAP_BINARY_PATH, _root / "unpacked" / "scrap");
    std::filesystem::create_symlink(_root / "unpacked" / "scrap", _root / "links" / "scrap");
    makeDummy("scrap-greet", "echo installed");
    const auto beside = _temp->writeFile("unpacked/scrap-greet", "#!/bin/sh\necho beside\n");
    std::filesystem::permissions(beside, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);

    for (const char* directory : { "unpacked", "links" }) {
        const auto result = runProgram({ (_root / directory / "scrap").string(), "greet" }, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << directory;
        EXPECT_EQ(result.exitCode, 0) << directory;
        EXPECT_EQ(result.stdoutText, "beside\n") << directory;
        EXPECT_TRUE(result.stderrText.empty()) << result.stderrText;
    }
    const auto installed = runScrap({ "greet" }, {}, _root);
    EXPECT_EQ(installed.stdoutText, "installed\n");
}

/**
 * What a mold of a library must state, for a test to add to.
 */
std::string libraryMold(const std::string& name, const std::string& version)
{
    return "name = \"" + name + "\"\nversion = \"" + version + "\"\nlicense = \"MIT\"\nurl = \"https://example.com/a.tar.gz\"\nsha256 = \"" + std::string(64, 'a') + "\"\nheaders = [\"" + name + ".h\"]\n";
}

/**
 * scrap mold check tells the file and the key of everything wrong in the
 * molds of a channel, to a reader or to a program, and passes good ones.
 */
TEST_F(CliE2ETest, ChecksMolds)
{
    writeFile("good/fmt/11.1.4/mold.toml", libraryMold("fmt", "11.1.4"));
    writeFile("good/spdlog/1.15.0/mold.toml", libraryMold("spdlog", "1.15.0") + "[dependencies]\nfmt = \"11.1\"\n");
    writeFile("bad/a/1.0/mold.toml", libraryMold("a", "1.0") + "nosuch = 1\n");
    writeFile("bad/b/1.0/mold.toml", libraryMold("b", "1.0") + "[platforms]\nsupported = [\"linux-x86_64\"]\nunsupported = [\"linux-x86_64\"]\n");
    writeFile("bad/c/1.0/mold.toml", libraryMold("c", "1.0") + "[dependencies]\nfmt = \"11.1\"\n");

    const auto good = runScrap({ "mold", "check", "good" }, {}, _root);
    EXPECT_EQ(good.exitCode, 0);
    EXPECT_EQ(good.stderrText, "     Checked 2 molds\n");

    const auto bad = runScrap({ "mold", "check", "bad" }, {}, _root);
    EXPECT_EQ(bad.exitCode, 1);
    EXPECT_TRUE(bad.stdoutText.empty()) << bad.stdoutText;
    EXPECT_NE(bad.stderrText.find("bad/a/1.0/mold.toml:7:10: error: nosuch: unknown key"), std::string::npos) << bad.stderrText;
    EXPECT_NE(bad.stderrText.find("bad/b/1.0/mold.toml:9:16: error: platforms.unsupported: 'linux-x86_64'"), std::string::npos) << bad.stderrText;
    EXPECT_NE(bad.stderrText.find("bad/c/1.0/mold.toml:8:1: error: dependencies.fmt: the channel has no mold"), std::string::npos) << bad.stderrText;

    const auto json = runScrap({ "mold", "check", "--json", "bad" }, {}, _root);
    EXPECT_EQ(json.exitCode, 1);
    EXPECT_TRUE(json.stderrText.empty()) << json.stderrText;
    EXPECT_NE(json.stdoutText.find("\"checked\": 3"), std::string::npos) << json.stdoutText;
    for (const char* key : { "nosuch", "platforms.unsupported", "dependencies.fmt" }) {
        EXPECT_NE(json.stdoutText.find("\"key\": \"" + std::string{ key } + "\""), std::string::npos) << json.stdoutText;
    }
}

/**
 * scrap mold check takes a mold, a directory or nothing, from wherever it
 * runs, and names the files as the path it was given does.
 */
TEST_F(CliE2ETest, ChecksTheMoldsThePathNames)
{
    writeFile("molds/a/1.0/mold.toml", libraryMold("a", "1.0") + "nosuch = 1\n");
    const std::filesystem::path version = _root / "molds" / "a" / "1.0";

    const std::vector<std::tuple<std::filesystem::path, std::vector<std::string>, std::string>> cases{
        { _root, { "molds" }, "molds/a/1.0/mold.toml" },
        { _root, { "./molds/" }, "molds/a/1.0/mold.toml" },
        { _root, { "molds/a/1.0/mold.toml" }, "molds/a/1.0/mold.toml" },
        { _root, { (version / "mold.toml").string() }, (version / "mold.toml").string() },
        { _root / "molds", {}, "a/1.0/mold.toml" },
        { version, { "mold.toml" }, "mold.toml" },
        { version, { "../.." }, "mold.toml" },
    };
    for (const auto& [directory, arguments, file] : cases) {
        std::vector<std::string> command{ "mold", "check" };
        command.insert(command.end(), arguments.begin(), arguments.end());

        const auto result = runScrap(command, {}, directory);

        EXPECT_EQ(result.exitCode, 1) << directory;
        EXPECT_TRUE(result.stderrText.starts_with(file + ":7:10: error: nosuch: ")) << result.stderrText;
    }
}

/**
 * The help, the usage errors and the version of scrap-mold name its commands
 * as they are typed to scrap, which finds it beside itself.
 */
TEST_F(CliE2ETest, RunsScrapMoldBesideScrap)
{
    _temp->makeDirectory("unpacked");
    std::filesystem::copy_file(SCRAP_BINARY_PATH, _root / "unpacked" / "scrap");
    std::filesystem::copy_file(SCRAP_MOLD_BINARY_PATH, _root / "unpacked" / "scrap-mold");
    const auto run = [&](std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), (_root / "unpacked" / "scrap").string());
        return runProgram(arguments, {}, _root);
    };

    EXPECT_NE(run({ "--help" }).stdoutText.find("mold          Check the molds of a channel\n"), std::string::npos);
    EXPECT_TRUE(run({ "mold", "--help" }).stdoutText.starts_with("USAGE: scrap mold <COMMAND>\n"));
    EXPECT_TRUE(run({ "help", "mold", "check" }).stdoutText.starts_with("USAGE: scrap mold check [OPTIONS] [path]\n"));
    EXPECT_EQ(run({ "mold", "--version" }).stdoutText, "scrap-mold" + run({ "--version" }).stdoutText.substr(std::string_view{ "scrap" }.size()));
    EXPECT_EQ(run({ "mold" }).exitCode, 2);
    EXPECT_EQ(run({ "mold", "nosuch" }).exitCode, 2);
}

/**
 * An external command that does not answer is stopped when a signal ends
 * scrap. The command sends the signal itself, so scrap is sure to be
 * waiting for it, and opens the FIFO first, which closes once it is gone.
 */
TEST_F(CliE2ETest, LeavesNoExternalCommandRunningWhenASignalEndsIt)
{
    ASSERT_EQ(::mkfifo((_root / "held").c_str(), 0600), 0) << std::strerror(errno);
    const int held = ::open((_root / "held").c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    ASSERT_GE(held, 0) << std::strerror(errno);
    makeDummy("scrap-hung", "exec 3> '" + (_root / "held").string() + "'\necho started >&3\nkill -TERM $PPID\nexec sleep 30");

    const auto result = runScrap({ "--help" }, {}, _root);

    EXPECT_FALSE(result.exitedNormally);
    EXPECT_EQ(result.signal, SIGTERM);
    std::array<char, 8> started{};
    EXPECT_EQ(::read(held, started.data(), started.size()), 8);
    EXPECT_TRUE(comesToRead(held, 0)) << "the external command still runs";
    ::close(held);
}

/**
 * An external command whose name holds a dot is taken as the command it
 * names, as one without a dot is, also where a nested command has the parts
 * as names.
 */
TEST_F(CliE2ETest, ExternalNameWithADotIsTakenAsOneName)
{
    for (const std::string name : { "greet.sh", "toolchain.list" }) {
        makeDummy("scrap-" + name, "echo \"" + name + " called\"");

        auto dotted = runScrap({ name }, {}, _root);

        ASSERT_TRUE(dotted.exitedNormally) << name;
        EXPECT_EQ(dotted.exitCode, 0) << name;
        EXPECT_EQ(dotted.stdoutText, name + " called\n");
        EXPECT_TRUE(dotted.stderrText.empty()) << dotted.stderrText;
    }
}

/**
 * A word joined by a dot names no nested command and no option of one; it
 * is refused as the word it is, whatever else is wrong after it.
 */
TEST_F(CliE2ETest, DottedWordNamesNoNestedCommand)
{
    const std::vector<std::pair<std::vector<std::string>, std::string>> commandLines{
        { { "toolchain.list" }, "toolchain.list" },
        { { "--build.release" }, "--build.release" },
        { { "toolchain.list", "extra" }, "toolchain.list" },
    };
    for (const auto& [args, word] : commandLines) {
        auto result = runScrap(args, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << word;
        EXPECT_EQ(result.exitCode, 2) << word;
        EXPECT_TRUE(result.stdoutText.empty()) << word << ": " << result.stdoutText;
        EXPECT_EQ(result.stderrText, "The following argument was not expected: " + word + "\nRun 'scrap --help' for usage information.\n");
    }
}

/**
 * Help asked for a dotted word answers as help does for that word.
 */
TEST_F(CliE2ETest, HelpForADottedWordAnswersAsHelpDoes)
{
    auto asked = runScrap({ "toolchain.list", "--help" }, {}, _root);
    auto help = runScrap({ "help", "toolchain.list" }, {}, _root);

    ASSERT_TRUE(asked.exitedNormally);
    EXPECT_EQ(asked.exitCode, 2);
    EXPECT_EQ(asked.exitCode, help.exitCode);
    EXPECT_EQ(asked.stdoutText, help.stdoutText);
    EXPECT_EQ(asked.stderrText, help.stderrText);
}

/**
 * An external command whose name the parser cannot hold is left out with a
 * warning, so the other commands and the help still work.
 */
TEST_F(CliE2ETest, ExternalNameTheParserCannotHoldIsLeftOut)
{
    makeDummy("scrap-a:b", "echo \"a:b called\"");
    const auto warning = "warning: command 'a:b' cannot be used as a command name; ignoring " + (_root / "bin" / "scrap-a:b").string() + "\n";

    auto version = runScrap({ "version" }, {}, _root);
    auto help = runScrap({ "--help" }, {}, _root);

    ASSERT_TRUE(version.exitedNormally);
    EXPECT_EQ(version.exitCode, 0);
    EXPECT_TRUE(isVersionBanner(trim(version.stdoutText))) << "stdout: " << version.stdoutText;
    EXPECT_EQ(version.stderrText, warning);
    ASSERT_TRUE(help.exitedNormally);
    EXPECT_EQ(help.exitCode, 0);
    EXPECT_EQ(help.stdoutText.find("a:b"), std::string::npos) << help.stdoutText;
    EXPECT_EQ(help.stderrText, warning);
}

/**
 * Each name the parser cannot hold is left out the same way, and the warning
 * shows a control character as text.
 */
TEST_F(CliE2ETest, EveryExternalNameTheParserCannotHoldIsLeftOut)
{
    const std::vector<std::pair<std::string, std::string>> names{
        { "a=b", "a=b" },
        { "a b", "a b" },
        { "a{b", "a{b" },
        { "!x", "!x" },
        { "-x", "-x" },
        { "", "" },
        { std::string{ "a" } + '\x01' + "b", "a\\x01b" },
    };
    for (const auto& [name, shown] : names) {
        makeDummy("scrap-" + name, "exit 0");

        auto result = runScrap({ "version" }, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << shown;
        EXPECT_EQ(result.exitCode, 0) << shown;
        EXPECT_NE(result.stderrText.find("warning: command '" + shown + "' cannot be used as a command name; ignoring "), std::string::npos) << result.stderrText;
        std::filesystem::remove(_root / "bin" / ("scrap-" + name));
    }
}

// --- TS-03: project scope with no scrap.toml (honest scope: graceful only) ----

TEST_F(CliE2ETest, ProjectScopeNoConfig)
{
    // No scrap.toml is created in _root. StubScriptsReader always returns an
    // empty script list regardless of project contents, so this only proves
    // a config-less project run does not crash and still lists builtins -
    // it does NOT exercise dynamic [scripts] parsing. That is covered by the
    // unit-level ProjectCommandResolverTest against a real ScriptsReader.
    auto result = runScrap({ "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stdoutText.find("Built-in Commands"), std::string::npos);
    EXPECT_EQ(result.stdoutText.find("totally-fake-project-script"), std::string::npos);
}

/**
 * An external command is named by its filename, which can hold any byte, so
 * the error for one that cannot be started shows a byte a terminal acts on as
 * text.
 */
TEST_F(CliE2ETest, ExternalNameIsShownAsText)
{
    // U+009B, CSI among the C1 control characters. Every file system the
    // tests run on can hold it, since it is well-formed UTF-8.
    const std::string name = "\xc2\x9b"
                             "x";
    const auto command = _temp->writeFile("bin/scrap-" + name, "no program\n");
    std::filesystem::permissions(command, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);

    auto result = runScrap({ name }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: cannot run '" + (_root / "bin").string() + "/scrap-\\xC2\\x9Bx': " + std::make_error_code(std::errc::executable_format_error).message() + "\nhint: check that the executable can be run on this system\n");
}

// --- TS-04: builtin vs external name collision priority ------------------------

TEST_F(CliE2ETest, Priority)
{
    makeDummy("scrap-greet", "echo \"greet called\"");
    makeDummy("scrap-version", "echo \"external version\"");

    auto result = runScrap({ "version" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(isVersionBanner(trim(result.stdoutText))) << "stdout: " << result.stdoutText;
    EXPECT_NE(result.stderrText.find("warning: command 'version' already registered; ignoring duplicate"), std::string::npos);
}

// --- TS-05: global help integration ---------------------------------------------

TEST_F(CliE2ETest, HelpIntegration)
{
    auto result = runScrap({ "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    for (const auto* expected : { "USAGE: scrap",
                                  "Built-in Commands",
                                  "Project Commands",
                                  "Toolchain Commands",
                                  "See 'scrap help <command>'" }) {
        EXPECT_NE(result.stdoutText.find(expected), std::string::npos) << "missing: " << expected;
    }
}

// --- help command without an argument -------------------------------------------

TEST_F(CliE2ETest, HelpWithoutArgumentListsCommands)
{
    auto result = runScrap({ "help" }, {}, _root);
    auto flag = runScrap({ "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stderrText.empty()) << result.stderrText;
    EXPECT_NE(result.stdoutText.find("USAGE: scrap"), std::string::npos) << result.stdoutText;
    EXPECT_EQ(result.stdoutText, flag.stdoutText);
}

TEST_F(CliE2ETest, HelpForACommandShowsItsUsage)
{
    auto result = runScrap({ "help", "build" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stdoutText.find("USAGE: scrap build [OPTIONS] [path]"), std::string::npos) << result.stdoutText;
    EXPECT_NE(result.stdoutText.find("--release"), std::string::npos) << result.stdoutText;
    EXPECT_NE(result.stdoutText.find("Build with the release profile\n"), std::string::npos) << result.stdoutText;
}

TEST_F(CliE2ETest, HelpNamesTheValueAnOptionTakes)
{
    auto build = runScrap({ "build", "--help" }, {}, _root);
    auto run = runScrap({ "run", "--help" }, {}, _root);

    ASSERT_TRUE(build.exitedNormally);
    EXPECT_EQ(build.exitCode, 0);
    EXPECT_NE(build.stdoutText.find("\n    --release          Build with the release profile\n"
                                    "    --target <name>    Build only this target\n"
                                    "    -j, --jobs <n>     Run this many build steps at once\n"
                                    "    --locked           Fail if scrap.lock has to be updated\n"
                                    "    --offline          Fail if a dependency has to be fetched\n"),
              std::string::npos)
        << build.stdoutText;
    ASSERT_TRUE(run.exitedNormally);
    EXPECT_EQ(run.exitCode, 0);
    EXPECT_NE(run.stdoutText.find("\n    --bin <name>      Run this executable\n"), std::string::npos) << run.stdoutText;
}

TEST_F(CliE2ETest, HelpForAnUnknownCommandFails)
{
    auto result = runScrap({ "help", "nosuch" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "error: unknown command 'nosuch'\nhint: run 'scrap --help' to list the commands\n");
}

TEST_F(CliE2ETest, HelpForAnEmptyCommandNameFails)
{
    auto result = runScrap({ "help", "" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "error: unknown command ''\nhint: run 'scrap --help' to list the commands\n");
}

/**
 * The name reported back is written as text: an escape sequence in it reaches
 * the terminal as \xNN rather than as an instruction to act on, while letters
 * stay as the user typed them.
 */
TEST_F(CliE2ETest, HelpForAnUnknownCommandWritesTheNameAsText)
{
    // The name holds U+65E5 and an escape sequence that names a terminal.
    auto result = runScrap({ "help", "\xe6\x97\xa5x\x1b]0;pwn\x07" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: unknown command '\xe6\x97\xa5x\\x1B]0;pwn\\x07'"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find('\x1b'), std::string::npos);
    EXPECT_EQ(result.stderrText.find('\x07'), std::string::npos);
}

TEST_F(CliE2ETest, HelpForANestedCommandShowsItsUsage)
{
    auto result = runScrap({ "toolchain", "list", "--help" }, {}, _root);
    auto shortFlag = runScrap({ "toolchain", "update", "-h" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stderrText.empty()) << result.stderrText;
    EXPECT_EQ(result.stdoutText,
              "USAGE: scrap toolchain list [OPTIONS]\n"
              "\n"
              "Display the toolchains to choose from\n"
              "\n"
              "OPTIONS:\n"
              "    --remote    Display the toolchains of the index the host can install, as last fetched\n"
              "    --all       With --remote, display every toolchain of the index, with why the host cannot install one\n");
    ASSERT_TRUE(shortFlag.exitedNormally);
    EXPECT_EQ(shortFlag.exitCode, 0);
    EXPECT_EQ(shortFlag.stdoutText,
              "USAGE: scrap toolchain update\n"
              "\n"
              "Fetch the toolchain index and show what changed\n");
}

TEST_F(CliE2ETest, HelpForANestedCommandTakesItsWords)
{
    auto result = runScrap({ "help", "toolchain", "list" }, {}, _root);
    auto flag = runScrap({ "toolchain", "list", "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stderrText.empty()) << result.stderrText;
    EXPECT_EQ(result.stdoutText,
              "USAGE: scrap toolchain list [OPTIONS]\n"
              "\n"
              "Display the toolchains to choose from\n"
              "\n"
              "OPTIONS:\n"
              "    --remote    Display the toolchains of the index the host can install, as last fetched\n"
              "    --all       With --remote, display every toolchain of the index, with why the host cannot install one\n");
    EXPECT_EQ(result.stdoutText, flag.stdoutText);
}

TEST_F(CliE2ETest, HelpShowsItTakesSeveralWords)
{
    auto result = runScrap({ "help", "help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stdoutText.find("USAGE: scrap help [command]...\n"), std::string::npos) << result.stdoutText;
}

TEST_F(CliE2ETest, HelpForAnUnknownNestedCommandFails)
{
    auto result = runScrap({ "help", "toolchain", "nosuch" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "error: unknown command 'toolchain nosuch'\nhint: run 'scrap toolchain --help' to list its commands\n");
}

TEST_F(CliE2ETest, HelpPastACommandWithoutSubcommandsFails)
{
    auto result = runScrap({ "help", "clean", "nosuch" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "error: unknown command 'clean nosuch'\nhint: run 'scrap clean --help' for its usage\n");
}

TEST_F(CliE2ETest, HelpFlagAfterAnUnknownNestedCommandFails)
{
    auto before = runScrap({ "toolchain", "nosuch", "--help" }, {}, _root);
    auto after = runScrap({ "toolchain", "--help", "nosuch" }, {}, _root);

    for (const auto& result : { before, after }) {
        ASSERT_TRUE(result.exitedNormally);
        EXPECT_EQ(result.exitCode, 2);
        EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
        EXPECT_EQ(result.stderrText, "error: unknown command 'toolchain nosuch'\nhint: run 'scrap toolchain --help' to list its commands\n");
    }
}

TEST_F(CliE2ETest, HelpFlagAfterAnUnknownWordBeforeACommandFails)
{
    auto result = runScrap({ "toolchain", "nosuch", "list", "--help" }, {}, _root);
    auto words = runScrap({ "help", "toolchain", "nosuch", "list" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "error: unknown command 'toolchain nosuch list'\nhint: run 'scrap toolchain --help' to list its commands\n");
    EXPECT_EQ(result.stderrText, words.stderrText);
}

TEST_F(CliE2ETest, HelpFlagPastACommandWithoutSubcommandsFails)
{
    auto result = runScrap({ "toolchain", "list", "nosuch", "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "error: unknown command 'toolchain list nosuch'\nhint: run 'scrap toolchain list --help' for its usage\n");
}

TEST_F(CliE2ETest, HelpFlagAfterAnUnknownCommandFails)
{
    auto result = runScrap({ "nosuch", "--help" }, {}, _root);
    auto words = runScrap({ "help", "nosuch" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, words.stderrText);
}

TEST_F(CliE2ETest, HelpFlagAfterAPositionalShowsTheCommand)
{
    auto result = runScrap({ "clean", "somepath", "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stderrText.empty()) << result.stderrText;
    EXPECT_NE(result.stdoutText.find("USAGE: scrap clean [path]\n"), std::string::npos) << result.stdoutText;
}

TEST_F(CliE2ETest, HelpForACommandWithSubcommandsListsThem)
{
    auto result = runScrap({ "toolchain", "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stdoutText.find("USAGE: scrap toolchain <COMMAND>\n"), std::string::npos) << result.stdoutText;
    EXPECT_NE(result.stdoutText.find("    list "), std::string::npos) << result.stdoutText;
}

// --- TS-06: unknown command -------------------------------------------------------

TEST_F(CliE2ETest, UnknownCommand)
{
    auto result = runScrap({ "nonexistent" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_NE(result.stderrText.find("Run 'scrap --help' for usage information"), std::string::npos);
}

/**
 * The parser writes the argument it did not expect into its message, and that
 * message is written as text.
 */
TEST_F(CliE2ETest, AnUnexpectedArgumentIsWrittenAsText)
{
    // The argument holds U+65E5 and an escape sequence that names a terminal.
    auto result = runScrap({ "new", "hello", "\xe6\x97\xa5x\x1b]0;pwn\x07" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("\xe6\x97\xa5x\\x1B]0;pwn\\x07"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find('\x1b'), std::string::npos);
    EXPECT_EQ(result.stderrText.find('\x07'), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(_root / "hello"));
}

/**
 * A usage error in the command line ends with status 2, whether the parser
 * or help finds it.
 */
TEST_F(CliE2ETest, UsageErrorsInTheCommandLineEndWithStatus2)
{
    const std::vector<std::vector<std::string>> commandLines{
        {},
        { "nosuch" },
        { "toolchain", "nosuch" },
        { "build", "--bogus" },
        { "new" },
        { "version", "--", "a" },
        { "help", "nosuch" },
        { "nosuch", "--help" },
        { "toolchain.list" },
        { "--build.release" },
        { "toolchain.list", "--help" },
        { "--toolchain.help" },
    };
    for (const auto& args : commandLines) {
        std::string typed = "scrap";
        for (const auto& arg : args) {
            typed += " " + arg;
        }

        auto result = runScrap(args, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << typed << ": " << result.stderrText;
        EXPECT_EQ(result.exitCode, 2) << typed << ": " << result.stderrText;
        EXPECT_TRUE(result.stdoutText.empty()) << typed << ": " << result.stdoutText;
    }
}

/**
 * A group of commands typed without one of them fails and points at the list
 * of its commands.
 */
TEST_F(CliE2ETest, AGroupOfCommandsWithoutACommandFails)
{
    auto result = runScrap({ "toolchain" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "error: 'scrap toolchain' needs a command\nhint: run 'scrap toolchain --help' to list its commands\n");
}

/**
 * Templates have no commands: template is an unknown command and help does not
 * list it.
 */
TEST_F(CliE2ETest, TemplateIsAnUnknownCommand)
{
    std::filesystem::create_directories(_root / "empty");
    const std::vector<std::string> env{ "PATH=" + (_root / "empty").string() };
    const std::vector<std::vector<std::string>> commandLines{ { "template" }, { "template", "list" }, { "template", "update" } };
    for (const auto& args : commandLines) {
        auto result = runScrap(args, env, _root);

        ASSERT_TRUE(result.exitedNormally);
        EXPECT_EQ(result.exitCode, 2) << result.stderrText;
        EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
        EXPECT_NE(result.stderrText.find("Run 'scrap --help' for usage information"), std::string::npos) << result.stderrText;
    }
    auto help = runScrap({ "--help" }, env, _root);

    ASSERT_TRUE(help.exitedNormally);
    EXPECT_EQ(help.stdoutText.find("Template Commands"), std::string::npos) << help.stdoutText;
    EXPECT_EQ(help.stdoutText.find("\n    template "), std::string::npos) << help.stdoutText;
}

// --- TS-08: metadata actually fetched via --scrap-metadata ----------------------

TEST_F(CliE2ETest, MetadataFetch)
{
    // The --scrap-metadata and --help responses are deliberately disjoint
    // (unlike TS-02's dummy, where --help's text is a superstring of
    // --scrap-metadata's): if metadata fetching silently fell back to
    // --help instead of using --scrap-metadata, this dummy would still make
    // "greet" appear in the output, but the --scrap-metadata-only marker
    // below would not.
    makeDummy("scrap-greet", R"(case "$1" in
  --scrap-metadata) echo "metadata-greets-you" ;;
  --help) echo "greet help text" ;;
  *) echo "greet called" ;;
esac)");

    auto result = runScrap({ "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stdoutText.find("greet"), std::string::npos);
    EXPECT_NE(result.stdoutText.find("metadata-greets-you"), std::string::npos);
}

/**
 * An external command answers --scrap-metadata with a description of its
 * own, so the listing shows what a terminal would act on in it as text.
 */
TEST_F(CliE2ETest, ExternalDescriptionIsShownAsText)
{
    // An OSC sequence that rewrites the terminal's title.
    makeDummy("scrap-greet", R"(case "$1" in
  --scrap-metadata) printf 'greets you \033]0;pwn\007\n' ;;
esac)");

    auto listing = runScrap({ "--help" }, {}, _root);

    ASSERT_TRUE(listing.exitedNormally);
    EXPECT_EQ(listing.exitCode, 0);
    EXPECT_NE(listing.stdoutText.find("greets you \\x1B]0;pwn\\x07\n"), std::string::npos) << listing.stdoutText;
    EXPECT_EQ(listing.stdoutText.find('\x1b'), std::string::npos);
}

/**
 * An external command is asked for its description by the help that lists it,
 * and by no other command.
 */
TEST_F(CliE2ETest, OnlyHelpThatListsAnExternalCommandAsksIt)
{
    const std::filesystem::path asked = _root / "asked";
    for (const std::string name : { "greet", "wave" }) {
        makeDummy("scrap-" + name,
                  "if [ \"$1\" = --scrap-metadata ]; then echo " + name + " >> '" + asked.string() + "'; echo \"describes " + name + "\"; fi");
    }
    using Names = std::multiset<std::string>;
    const std::vector<std::pair<std::vector<std::string>, Names>> commandLines{
        { { "--help" }, { "greet", "wave" } },
        { { "help" }, { "greet", "wave" } },
        { { "help", "greet" }, {} },
        { { "greet", "--help" }, {} },
        { { "build", "--help" }, {} },
        { { "help", "build" }, {} },
        { { "build" }, {} },
        { { "greet" }, {} },
        { { "--version" }, {} },
        { {}, {} },
    };
    for (const auto& [args, expected] : commandLines) {
        const std::string commandLine = ::testing::PrintToString(args);
        std::filesystem::remove(asked);

        const auto result = runScrap(args, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << commandLine;
        std::ifstream record(asked);
        const Names names{ std::istream_iterator<std::string>(record), std::istream_iterator<std::string>() };
        EXPECT_EQ(names, expected) << commandLine;
        for (const std::string& name : expected) {
            EXPECT_NE(result.stdoutText.find("describes " + name), std::string::npos) << commandLine << result.stdoutText;
        }
    }
}

/**
 * Each of the two external commands answers only while the other is asked.
 */
TEST_F(CliE2ETest, HelpAsksTheExternalCommandsAtTheSameTime)
{
    makeMeetingPoint();
    const std::string meeting = "'" + (_root / "meeting").string() + "'";
    makeDummy("scrap-greet", "echo met > " + meeting + "\necho 'describes greet'");
    makeDummy("scrap-wave", "read -r line < " + meeting + "\necho 'describes wave'");

    const auto result = runScrap({ "--help" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stdoutText.find("describes greet"), std::string::npos) << result.stdoutText;
    EXPECT_NE(result.stdoutText.find("describes wave"), std::string::npos) << result.stdoutText;
}

// --- TS-09: all version forms agree ----------------------------------------------

TEST_F(CliE2ETest, VersionForms)
{
    std::vector<std::string> banners;

    for (const auto& args :
         { std::vector<std::string>{ "version" }, std::vector<std::string>{ "--version" }, std::vector<std::string>{ "-V" } }) {
        auto result = runScrap(args, {}, _root);

        ASSERT_TRUE(result.exitedNormally);
        EXPECT_EQ(result.exitCode, 0);

        const std::string banner = trim(result.stdoutText);
        EXPECT_TRUE(isVersionBanner(banner)) << "banner: " << banner;
        banners.push_back(banner);
    }

    ASSERT_EQ(banners.size(), 3U);
    EXPECT_EQ(banners[0], banners[1]);
    EXPECT_EQ(banners[1], banners[2]);
}

// --- build: locating the project and reading its manifest ----------------------

TEST_F(CliE2ETest, BuildOutsideAProject)
{
    if (insideAProject(std::filesystem::canonical(_root))) {
        GTEST_SKIP() << "the temp location is inside a scrap project";
    }
    const std::string searched = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "build" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: could not find scrap.toml in '" + searched + "' or any parent directory\n"), std::string::npos)
        << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: "), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildReportsAManifestErrorWithItsLocation)
{
    writeFile("scrap.toml", "[package]\nversion = \"0.1.0\"\n");
    const std::string manifest = (std::filesystem::canonical(_root) / "scrap.toml").string();

    auto result = runScrap({ "build" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find(manifest + ":1:1: error: package.name: required key is missing\n"), std::string::npos)
        << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: "), std::string::npos) << result.stderrText;
}

/**
 * The manifest belongs to the project being built, and the parser quotes
 * the bytes it read, so neither a key it names nor a value it could not read
 * reaches the terminal as bytes.
 */
TEST_F(CliE2ETest, BuildReportsAManifestErrorAsText)
{
    const std::string manifest = (std::filesystem::canonical(_root) / "scrap.toml").string();
    const std::vector<std::pair<std::string, std::string>> cases{
        { "\"k\\u001b]0;t\\u0007\" = 1", ": error: package.k\\x1B]0;t\\x07: unknown key; expected one of name version std c-std\n" },
        { "x = tr\x1b", ": error: Error while parsing boolean: expected 'true', saw 'tr\\x1B'\n" },
    };
    for (const auto& [line, shown] : cases) {
        writeFile("scrap.toml", std::string{ ValidManifest } + line + "\n");

        auto result = runScrap({ "build" }, {}, _root);

        ASSERT_TRUE(result.exitedNormally) << line;
        EXPECT_EQ(result.exitCode, 1) << line;
        EXPECT_NE(result.stderrText.find(shown), std::string::npos) << result.stderrText;
        EXPECT_EQ(result.stderrText.find('\x1b'), std::string::npos) << result.stderrText;
        EXPECT_EQ(result.stderrText.rfind(manifest, 0), 0U) << result.stderrText;
    }
}

TEST_F(CliE2ETest, BuildFindsTheProjectAboveTheWorkingDirectory)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    std::filesystem::create_directories(_root / "src" / "detail");

    auto result = runScrap({ "build" }, { dummyCompiler() }, _root / "src" / "detail");

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("Finished debug build\n"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildTakesAPathRelativeToTheWorkingDirectory)
{
    // Run from outside any project, so success can only come from the path.
    if (insideAProject(std::filesystem::canonical(_root))) {
        GTEST_SKIP() << "the temp location is inside a scrap project";
    }
    writeFile("app/scrap.toml", ValidManifest);
    writeFile("app/src/main.cpp", MainSource);
    std::filesystem::create_directories(_root / "elsewhere");

    auto result = runScrap({ "build", "../app" }, { dummyCompiler() }, _root / "elsewhere");

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("Finished debug build\n"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildRejectsAPathThatIsNotADirectory)
{
    // Inside a project, so a search from the missing path would have found one.
    writeFile("scrap.toml", ValidManifest);
    const std::string missing = (std::filesystem::canonical(_root) / "missing").string();

    auto result = runScrap({ "build", "missing" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: '" + missing + "' is not a directory\n"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildReportsAPathItCannotAccess)
{
    writeFile("scrap.toml", ValidManifest);
    std::filesystem::create_symlink("loop-b", _root / "loop-a");
    std::filesystem::create_symlink("loop-a", _root / "loop-b");
    const std::string loop = (std::filesystem::canonical(_root) / "loop-a").string();

    auto result = runScrap({ "build", "loop-a" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: cannot access '" + loop + "': "), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: check the permissions of the path\n"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildRejectsAnEmptyPath)
{
    // Inside a project, so reading the empty path as the working directory would succeed.
    writeFile("scrap.toml", ValidManifest);

    auto result = runScrap({ "build", "" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: the path argument is empty\n"), std::string::npos) << result.stderrText;
}

// --- build: deciding what to build ---------------------------------------------

TEST_F(CliE2ETest, BuildReportsAProjectWithNothingToBuild)
{
    writeFile("scrap.toml", ValidManifest);
    const std::string project = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "build" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: no target to build in '" + project + "'\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: "), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildAcceptsAManifestThatDeclaresNothingToBuild)
{
    // An empty declaration is a statement, not an omission, so it is not an
    // error; a project that builds nothing needs no compiler to say so.
    writeFile("scrap.toml", ManifestWithoutTargets);
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "build" }, { "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText.find("Using the system compiler"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Finished debug build\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(readFile("build/debug/compile_commands.json"), "[]\n");
}

TEST_F(CliE2ETest, BuildReportsASourceDirectoryItCannotRead)
{
    // The sources are read before the compiler is looked for, so nothing
    // reaches standard output: a problem in the project comes first.
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/locked/hidden.cpp", MainSource);
    const std::filesystem::path locked = _root / "src" / "locked";
    const std::string lockedPath = (std::filesystem::canonical(_root) / "src" / "locked").string();

    std::error_code ec;
    std::filesystem::permissions(locked, std::filesystem::perms::none, ec);
    ASSERT_FALSE(ec) << ec.message();
    // A user who reads the directory anyway, root among them, cannot observe
    // the failure; the fixture is restored before skipping so it can be removed.
    const std::filesystem::directory_iterator probe(locked, ec);
    if (! ec) {
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);
        GTEST_SKIP() << "this user reads a directory with no permissions";
    }

    auto result = runScrap({ "build" }, { dummyCompiler() }, _root);

    std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: cannot read '" + lockedPath + "': "), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: check the permissions of the path\n"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildNamesWhatItLeavesOutAndGoesOn)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/Helper.CPP", MainSource);

    auto result = runScrap({ "build" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("warning: leaving out 'src/Helper.CPP', whose extension is not .cpp, .cc, .cxx or .c in lower case\n"),
              std::string::npos)
        << result.stderrText;
    EXPECT_EQ(result.stderrText.find("Compiling app (src/Helper.CPP)"), std::string::npos) << result.stderrText;
}

// --- build: choosing the compiler ----------------------------------------------

TEST_F(CliE2ETest, BuildReportsTheCompilerTheVariableNames)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    makeDummy("my-compiler", "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "my-compiler").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("Using the system compiler '" + compiler + "' (from CXX)\n"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildReportsThatNoCompilerIsAvailable)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "build" }, { "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: no C++ compiler found\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: "), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildReportsACompilerRequestItCannotRun)
{
    // CXX is the path of one program, so a value carrying a launcher names no
    // file, and the request is reported rather than passed over.
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "build" }, { "CXX=ccache g++" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: CXX names 'ccache g++', which cannot be run\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: "), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildDoesNotReadItsOwnDirectoryForTheSystemCompiler)
{
    // A compiler in scrap's own directory is not one the system provides, so
    // the search must not find it there.
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    makeDummy("c++", "exit 0");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "build" }, { "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: no C++ compiler found\n"), std::string::npos) << result.stderrText;
}

// --- build: the compilation database -------------------------------------------

TEST_F(CliE2ETest, BuildWritesTheCommandForEachSource)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/util.cpp", MainSource);
    const std::string compilerOverride = dummyCompiler();
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "dummy-c++").string();
    const std::string project = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "build" }, { compilerOverride }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stderrText.find("Compiling app (src/main.cpp)\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(readFile("build/debug/compile_commands.json"),
              "[\n"
              "  {\n"
              "    \"directory\": \""
                  + project
                  + "\",\n"
                    "    \"file\": \"src/main.cpp\",\n"
                    "    \"arguments\": [\""
                  + compiler
                  + "\", \"-std=c++23\", \"-g\", \"-O0\", \"-Wall\", \"-Wextra\", \"-Wpedantic\", \"-I\", \"include\", "
                    "\"-c\", \"src/main.cpp\", \"-o\", "
                    "\"build/debug/obj/app/src/main.cpp.o\"],\n"
                    "    \"output\": \"build/debug/obj/app/src/main.cpp.o\"\n"
                    "  },\n"
                    "  {\n"
                    "    \"directory\": \""
                  + project
                  + "\",\n"
                    "    \"file\": \"src/util.cpp\",\n"
                    "    \"arguments\": [\""
                  + compiler
                  + "\", \"-std=c++23\", \"-g\", \"-O0\", \"-Wall\", \"-Wextra\", \"-Wpedantic\", \"-I\", \"include\", "
                    "\"-c\", \"src/util.cpp\", \"-o\", "
                    "\"build/debug/obj/app/src/util.cpp.o\"],\n"
                    "    \"output\": \"build/debug/obj/app/src/util.cpp.o\"\n"
                    "  }\n"
                    "]\n");
}

TEST_F(CliE2ETest, BuildWritesTheReleaseCommandsApartFromTheDebugOnes)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    const std::string compilerOverride = dummyCompiler();
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "dummy-c++").string();
    const std::string project = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "build", "--release" }, { compilerOverride }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Linking app (build/release/bin/app)\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Finished release build\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(readFile("build/release/compile_commands.json"),
              "[\n"
              "  {\n"
              "    \"directory\": \""
                  + project
                  + "\",\n"
                    "    \"file\": \"src/main.cpp\",\n"
                    "    \"arguments\": [\""
                  + compiler
                  + "\", \"-std=c++23\", \"-O3\", \"-DNDEBUG\", \"-Wall\", \"-Wextra\", \"-Wpedantic\", \"-I\", \"include\", "
                    "\"-c\", \"src/main.cpp\", \"-o\", "
                    "\"build/release/obj/app/src/main.cpp.o\"],\n"
                    "    \"output\": \"build/release/obj/app/src/main.cpp.o\"\n"
                    "  }\n"
                    "]\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug"));
}

TEST_F(CliE2ETest, BuildForReleaseEmptiesOnlyTheReleaseDatabase)
{
    writeFile("scrap.toml", ManifestWithoutTargets);
    writeFile("build/debug/compile_commands.json", "kept\n");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "build", "--release" }, { "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText, "    Finished release build\n");
    EXPECT_EQ(readFile("build/release/compile_commands.json"), "[]\n");
    EXPECT_EQ(readFile("build/debug/compile_commands.json"), "kept\n");
}

TEST_F(CliE2ETest, NewProjectBuildsWithACompilationDatabase)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;

    auto result = runScrap({ "build" }, { dummyCompiler() }, _root / "work" / "hello");

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    const std::string database = readFile("work/hello/build/debug/compile_commands.json");
    EXPECT_NE(database.find("\"file\": \"src/main.cpp\""), std::string::npos) << database;
    EXPECT_NE(database.find("\"-std=c++23\""), std::string::npos) << database;
    EXPECT_NE(database.find("\"output\": \"build/debug/obj/hello/src/main.cpp.o\""), std::string::npos) << database;
}

TEST_F(CliE2ETest, BuildEmptiesTheDatabaseOfAProjectThatNowBuildsNothing)
{
    // Commands left from an earlier build would keep an editor compiling
    // sources the project no longer builds.
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    const std::string compilerOverride = dummyCompiler();
    auto first = runScrap({ "build" }, { compilerOverride }, _root);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;
    ASSERT_NE(readFile("build/debug/compile_commands.json"), "[]\n");

    writeFile("scrap.toml", ManifestWithoutTargets);
    auto result = runScrap({ "build" }, { compilerOverride }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(readFile("build/debug/compile_commands.json"), "[]\n");
}

TEST_F(CliE2ETest, BuildReportsABuildDirectoryItCannotCreate)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("build", "a file where the build directory belongs\n");
    const std::string buildDirectory = (std::filesystem::canonical(_root) / "build" / "debug").string();

    auto result = runScrap({ "build" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: cannot create '" + buildDirectory + "': "), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: check what is already at that path\n"), std::string::npos) << result.stderrText;
}

// --- build: compiling and linking ----------------------------------------------

TEST_F(CliE2ETest, BuildReportsASourceItCannotCompile)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    makeDummy("failing-c++", "printf 'src/main.cpp:1:1: error: boom\\n' >&2\nexit 1");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "failing-c++").string();
    const std::string source = (std::filesystem::canonical(_root) / "src" / "main.cpp").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("src/main.cpp:1:1: error: boom\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("error: failed to compile '" + source + "' for 'app'\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: fix the errors reported above and run the command again\n"), std::string::npos)
        << result.stderrText;
    EXPECT_NE(readFile("build/debug/compile_commands.json"), "");
}

TEST_F(CliE2ETest, BuildLinksNothingOnceASourceFails)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/a.cpp", MainSource);
    writeFile("src/main.cpp", MainSource);
    makeDummy("picky-c++",
              "printf '%s\\n' \"$*\" >> calls.log\n"
              "case \"$*\" in *src/a.cpp*) printf 'no\\n' >&2; exit 1;; esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "picky-c++").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    const std::string calls = readFile("calls.log");
    EXPECT_NE(calls.find("-c src/a.cpp"), std::string::npos) << calls;
    EXPECT_EQ(calls.find("-o build/debug/bin/app"), std::string::npos) << calls;
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "bin" / "app"));
}

TEST_F(CliE2ETest, BuildCompilesSourcesAtTheSameTime)
{
    if (processorsForTheBuild() < 2) {
        GTEST_SKIP() << "a build on one processor compiles one source at a time";
    }
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/a.cpp", MainSource);
    writeFile("src/main.cpp", MainSource);
    makeMeetingPoint();
    // Each compilation opens the meeting point and waits there for the other,
    // so the build ends only when both compile at once.
    makeDummy("meeting-c++",
              "case \"$*\" in\n"
              "  *'-c src/a.cpp'*) read -r line < meeting;;\n"
              "  *'-c src/main.cpp'*) printf 'here\\n' > meeting;;\n"
              "esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "meeting-c++").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);
    releaseMeetingPoint();

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
}

/**
 * The jobs asked for run at once, whatever the processors of the host.
 */
TEST_F(CliE2ETest, BuildCompilesAsManySourcesAtOnceAsTheJobsAsk)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/a.cpp", MainSource);
    writeFile("src/main.cpp", MainSource);
    makeMeetingPoint();
    makeDummy("meeting-c++",
              "case \"$*\" in\n"
              "  *'-c src/a.cpp'*) read -r line < meeting;;\n"
              "  *'-c src/main.cpp'*) printf 'here\\n' > meeting;;\n"
              "esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "meeting-c++").string();

    auto result = runScrap({ "build", "-j", "2" }, { "CXX=" + compiler }, _root);
    releaseMeetingPoint();

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
}

/**
 * With one job, no step starts while another runs: each compilation holds
 * the directory "busy" while it runs and fails when another holds it.
 */
TEST_F(CliE2ETest, BuildWithOneJobRunsOneStepAtATime)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/a.cpp", MainSource);
    writeFile("src/b.cpp", MainSource);
    writeFile("src/main.cpp", MainSource);
    makeDummy("alone-c++",
              "mkdir busy || exit 1\n"
              "sleep 0.2\n"
              "rmdir busy\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "alone-c++").string();

    auto result = runScrap({ "build", "-j", "1" }, { "CXX=" + compiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
}

TEST_F(CliE2ETest, BuildAndRunWithOneJob)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");
    writeFile("src/answer.cpp", "int answer() { return 42; }\n");

    auto built = runScrap({ "build", "-j", "1" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(built.exitedNormally) << built.stderrText;
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;

    std::filesystem::remove_all(_root / "build");
    auto ran = runScrap({ "run", "-j", "1" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(ran.exitedNormally) << ran.stderrText;
    EXPECT_EQ(ran.exitCode, 0) << ran.stderrText;
    EXPECT_NE(ran.stderrText.find("     Running app (build/debug/bin/app)\n"), std::string::npos) << ran.stderrText;
}

TEST_F(CliE2ETest, BuildAndRunRefuseFewerThanOneJob)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);

    for (const char* const command : { "build", "run" }) {
        auto result = runScrap({ command, "-j", "0" }, { dummyCompiler() }, _root);

        ASSERT_TRUE(result.exitedNormally) << command;
        EXPECT_EQ(result.exitCode, 2) << command;
        EXPECT_EQ(result.stderrText, "--jobs: must be a whole number of 1 or more, not '0'\nRun 'scrap --help' for usage information.\n") << command;
        EXPECT_FALSE(std::filesystem::exists(_root / "build")) << command;
    }
}

TEST_F(CliE2ETest, BuildReportsEverySourceThatFailedAfterWhatTheCompilerWrote)
{
    if (processorsForTheBuild() < 2) {
        GTEST_SKIP() << "a build on one processor stops at the first source that fails";
    }
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/a.cpp", MainSource);
    writeFile("src/main.cpp", MainSource);
    makeMeetingPoint();
    // Both compilations are running when the first fails, so the second is
    // waited for and fails as well.
    makeDummy("meeting-c++",
              "case \"$*\" in\n"
              "  *'-c src/a.cpp'*) read -r line < meeting; printf 'src/a.cpp: error: a\\n' >&2; exit 1;;\n"
              "  *'-c src/main.cpp'*) printf 'here\\n' > meeting; printf 'src/main.cpp: error: main\\n' >&2; exit 1;;\n"
              "esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "meeting-c++").string();
    const std::string sources = (std::filesystem::canonical(_root) / "src").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);
    releaseMeetingPoint();

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    const std::string& text = result.stderrText;
    const std::size_t firstError = std::min(text.find("error: failed to compile '" + sources + "/a.cpp' for 'app'\n"),
                                            text.find("error: failed to compile '" + sources + "/main.cpp' for 'app'\n"));
    ASSERT_NE(firstError, std::string::npos) << text;
    EXPECT_NE(text.find("error: failed to compile '" + sources + "/a.cpp' for 'app'\n"), std::string::npos) << text;
    EXPECT_NE(text.find("error: failed to compile '" + sources + "/main.cpp' for 'app'\n"), std::string::npos) << text;
    EXPECT_LT(text.find("src/a.cpp: error: a\n"), firstError) << text;
    EXPECT_LT(text.find("src/main.cpp: error: main\n"), firstError) << text;
    EXPECT_TRUE(text.ends_with("'\nhint: fix the errors reported above and run the command again\n")) << text;
}

TEST_F(CliE2ETest, BuildReadsASourceNamedLikeAFileOfOptionsAsASource)
{
    // An argument starting with '@' names a file the compiler reads options
    // from, so a source named that way would decide the command it is built
    // with.
    writeFile("scrap.toml",
              "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[[bin]]\nname = \"app\"\nsrc = "
              "\"@options.cpp\"\n");
    writeFile("options.cpp", "-DINJECTED=1\n");
    makeDummy("echoing-c++", "printf '%s\\n' \"$*\" >> calls.log\nexit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "echoing-c++").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string calls = readFile("calls.log");
    EXPECT_NE(calls.find("-c ./@options.cpp"), std::string::npos) << calls;
    EXPECT_EQ(calls.find(" @options.cpp"), std::string::npos) << calls;
}

TEST_F(CliE2ETest, BuildWritesWhatTheCompilerSaysWithoutLettingItDriveTheTerminal)
{
    // A diagnostic quotes the source it read, which an untrusted project
    // decides the contents of.
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    makeDummy("shouting-c++", "printf 'title\\033]0;pwned\\007 and \\033[2J\\n' >&2\nexit 1");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "shouting-c++").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("title\\x1B]0;pwned"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find('\033'), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildLeavesColorOutOfOutputThatIsNotATerminal)
{
    // The compiler is asked for colour, since a build usually runs in a
    // terminal; captured output holds the diagnostic and not the sequences.
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    makeDummy("colorful-c++", "printf '\\033[01;31mred\\033[m\\033[K\\n' >&2\nexit 1");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "colorful-c++").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("red\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find('\033'), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildReportsMoreThanOneLibrary)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"a\"\n\n[[lib]]\nname = \"b\"\n");
    writeFile("src/core.cpp", "int answer() { return 42; }\n");

    auto result = runScrap({ "build" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: only one [[lib]] is supported per project\n"
              "hint: build the other libraries as projects of their own\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, BuildReportsALibraryWithoutSources)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"core\"\n");

    auto result = runScrap({ "build" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: the library 'core' has no sources\n"
              "hint: add sources under src/, or name one with src\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, BuildReportsAStandardTheCompilerCannotBuild)
{
    // The compiler answers as gcc 13, which has no C++26 to build against.
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\nstd = \"26\"\n");
    writeFile("src/main.cpp", MainSource);
    makeDummy("gcc13-c++",
              "case \"$*\" in *-dM*) printf '#define __GNUC__ 13\\n#define __GNUC_MINOR__ 3\\n';; esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "gcc13-c++").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: '" + compiler + "' does not support C++26\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nhint: use a newer compiler, or set std in scrap.toml to an older standard\n"), std::string::npos)
        << result.stderrText;
    EXPECT_NE(readFile("build/debug/compile_commands.json").find("\"-std=c++26\""), std::string::npos);
}

// --- build: with the compiler the platform provides ----------------------------

TEST_F(CliE2ETest, BuildsAndRunsAProjectWithTheRealCompiler)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;
    const std::filesystem::path project = _root / "work" / "hello";

    auto result = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Compiling hello (src/main.cpp)\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Finished debug build\n"), std::string::npos) << result.stderrText;
    ASSERT_TRUE(std::filesystem::is_regular_file(project / "build" / "debug" / "bin" / "hello"));

    auto ran = runProgram({ (project / "build" / "debug" / "bin" / "hello").string() }, {}, project);

    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
    EXPECT_EQ(ran.stdoutText, "Hello, world!\n");
}

TEST_F(CliE2ETest, BuildListsWhatTheRealCompilerReadBesideTheObject)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;

    auto result = runScrap({ "build" }, { realCompiler() }, _root / "work" / "hello", BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    // The compiler decides the order: Apple clang 21 names the SDKSettings.json
    // of the SDK before the source.
    const std::string listed = readFile("work/hello/build/debug/obj/hello/src/main.cpp.o.d");
    const std::vector<std::string> words = firstRuleWords(listed);
    ASSERT_FALSE(words.empty()) << listed;
    EXPECT_EQ(words.front(), "build/debug/obj/hello/src/main.cpp.o:") << listed;
    EXPECT_TRUE(std::ranges::contains(words | std::views::drop(1), std::string{ "src/main.cpp" })) << listed;
}

TEST_F(CliE2ETest, BuildsANewProjectForReleaseApartFromDebug)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;
    const std::filesystem::path project = _root / "work" / "hello";

    auto result = runScrap({ "build", "--release" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Linking hello (build/release/bin/hello)\n    Finished release build\n"), std::string::npos)
        << result.stderrText;
    ASSERT_TRUE(std::filesystem::is_regular_file(project / "build" / "release" / "bin" / "hello"));
    EXPECT_FALSE(std::filesystem::exists(project / "build" / "debug"));

    auto ran = runProgram({ (project / "build" / "release" / "bin" / "hello").string() }, {}, project);

    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
    EXPECT_EQ(ran.stdoutText, "Hello, world!\n");
}

TEST_F(CliE2ETest, BuildsEachProfileWithoutTouchingTheOther)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", ProfileSource);

    auto debug = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(debug.exitCode, 0) << debug.stderrText;
    auto release = runScrap({ "build", "--release" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(release.exitCode, 0) << release.stderrText;

    auto ranDebug = runProgram({ (_root / "build" / "debug" / "bin" / "app").string() }, {}, _root);
    auto ranRelease = runProgram({ (_root / "build" / "release" / "bin" / "app").string() }, {}, _root);

    EXPECT_EQ(ranDebug.stdoutText, "debug\n");
    EXPECT_EQ(ranRelease.stdoutText, "release\n");
    EXPECT_NE(readFile("build/debug/compile_commands.json").find("\"-O0\""), std::string::npos);
    EXPECT_NE(readFile("build/release/compile_commands.json").find("\"-O3\""), std::string::npos);
}

TEST_F(CliE2ETest, BuildsSeveralSourcesIntoOneExecutable)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");
    writeFile("src/answer.cpp", "int answer() { return 42; }\n");

    auto result = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "debug" / "obj" / "app" / "src" / "answer.cpp.o"));

    auto ran = runProgram({ (_root / "build" / "debug" / "bin" / "app").string() }, {}, _root);

    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

TEST_F(CliE2ETest, BuildsEveryTargetOrOnlyTheOneNamed)
{
    writeFile("scrap.toml", TwoExecutablesManifest);
    writeFile("src/shared.cpp", "int answer() { return 42; }\n");
    writeFile("src/main.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");
    writeFile("src/tool.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");

    auto all = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(all.exitedNormally) << all.stderrText;
    ASSERT_EQ(all.exitCode, 0) << all.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "debug" / "bin" / "app"));
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "debug" / "bin" / "tool"));

    std::filesystem::remove_all(_root / "build");
    auto one = runScrap({ "build", "--target", "tool" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(one.exitedNormally) << one.stderrText;
    ASSERT_EQ(one.exitCode, 0) << one.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "debug" / "bin" / "tool"));
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "bin" / "app"));
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "obj" / "app"));
    // The database still describes the target left unbuilt.
    EXPECT_NE(readFile("build/debug/compile_commands.json").find("\"output\": \"build/debug/obj/app/src/main.cpp.o\""), std::string::npos);
}

TEST_F(CliE2ETest, BuildsALibraryAndLinksItIntoTheExecutable)
{
    writeFile("scrap.toml", LibraryAndExecutableManifest);
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    writeFile("src/main.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");

    auto result = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Archiving core (build/debug/lib/libcore.a)\n"), std::string::npos) << result.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "debug" / "lib" / "libcore.a"));
    // The library's sources are compiled for the library alone, not again
    // for the executable that uses it.
    const std::string database = readFile("build/debug/compile_commands.json");
    EXPECT_NE(database.find("\"output\": \"build/debug/obj/core/src/core.cpp.o\""), std::string::npos) << database;
    EXPECT_EQ(database.find("build/debug/obj/app/src/core.cpp.o"), std::string::npos) << database;
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "obj" / "app" / "src" / "core.cpp.o"));

    auto ran = runProgram({ (_root / "build" / "debug" / "bin" / "app").string() }, {}, _root);

    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

/**
 * A library's own settings reach its compilation alone, and its public ones
 * reach both it and the executable that uses it, link included. Each source
 * stops the build with #error when it sees a define it should not, and the
 * executable links only if the object its library's public link flags name
 * is passed along.
 */
TEST_F(CliE2ETest, BuildPassesALibrarysPublicSettingsAndNotItsOwnToTheExecutable)
{
    writeFile("scrap.toml",
              std::string{ LibraryAndExecutableManifest } + "defines = [\"CORE_OWN\"]\n\n"
                                                            "[lib.public]\ndefines = [\"CORE_SHARED\"]\nlink-flags = [\"extra.o\"]\n");
    writeFile("src/core.cpp",
              "#if !defined(CORE_OWN) || !defined(CORE_SHARED)\n#error the library misses a setting\n#endif\n"
              "int extra();\nint answer() { return extra(); }\n");
    writeFile("src/main.cpp",
              "#ifdef CORE_OWN\n#error a setting the library keeps to itself reached the executable\n#endif\n"
              "#ifndef CORE_SHARED\n#error a public setting of the library missed the executable\n#endif\n"
              "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");
    writeFile("extra.cpp", "int extra() { return 42; }\n");
    auto extra = runProgram({ SCRAP_TEST_CXX, "-c", "extra.cpp", "-o", "extra.o" }, {}, _root, BuildTimeout);
    ASSERT_EQ(extra.exitCode, 0) << extra.stderrText;

    auto result = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    auto ran = runProgram({ (_root / "build" / "debug" / "bin" / "app").string() }, {}, _root);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

TEST_F(CliE2ETest, BuildsTheLibraryTheTargetNamedUses)
{
    writeFile("scrap.toml", LibraryAndExecutableManifest);
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    writeFile("src/main.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");

    auto result = runScrap({ "build", "--target", "app" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "debug" / "lib" / "libcore.a"));
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "debug" / "bin" / "app"));
}

TEST_F(CliE2ETest, RunStartsTheExecutableBesideALibrary)
{
    // The library is not a second program to choose between.
    writeFile("scrap.toml", LibraryAndExecutableManifest);
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    writeFile("src/main.cpp", "#include <cstdio>\nint answer();\nint main() { std::printf(\"%d\\n\", answer()); }\n");

    auto result = runScrap({ "run" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "42\n");
}

TEST_F(CliE2ETest, BuildLeavesNoObjectOfARemovedSourceInTheLibrary)
{
    writeFile("scrap.toml", LibraryAndExecutableManifest);
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    writeFile("src/gone.cpp", "int gone() { return 1; }\n");
    writeFile("src/main.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");
    auto first = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;
    ASSERT_NE(readFile("build/debug/lib/libcore.a").find("gone.cpp.o"), std::string::npos);

    std::filesystem::remove(_root / "src" / "gone.cpp");
    auto second = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_EQ(second.exitCode, 0) << second.stderrText;
    // An archive names each member in its header, so the name is absent once
    // the object is.
    const std::string library = readFile("build/debug/lib/libcore.a");
    EXPECT_NE(library.find("core.cpp.o"), std::string::npos);
    EXPECT_EQ(library.find("gone.cpp.o"), std::string::npos);
}

TEST_F(CliE2ETest, BuildReportsAnArchiverTheCompilerNamesAndCannotBeFound)
{
    writeFile("scrap.toml", LibraryAndExecutableManifest);
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    writeFile("src/main.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");
    makeDummy("named-ar-c++", std::string{ "case \"$1\" in -print-prog-name=ar) echo no-such-ar ;; *) exec " } + SCRAP_TEST_CXX + " \"$@\" ;; esac");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "named-ar-c++").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: cannot find the archiver 'no-such-ar' that '" + compiler + "' uses\n"
                                                                                                        "hint: install it, or set CXX to another compiler\n"),
              std::string::npos)
        << result.stderrText;
    // It is reported before anything is compiled, once the database is written.
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "obj"));
    EXPECT_NE(readFile("build/debug/compile_commands.json").find("\"file\": \"src/core.cpp\""), std::string::npos);
}

TEST_F(CliE2ETest, BuildReportsACompilerThatCannotNameItsArchiver)
{
    writeFile("scrap.toml", LibraryAndExecutableManifest);
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    writeFile("src/main.cpp", "int answer();\nint main() { return answer() == 42 ? 0 : 1; }\n");
    makeDummy("mute-c++", std::string{ "case \"$1\" in -print-prog-name=ar) exit 1 ;; *) exec " } + SCRAP_TEST_CXX + " \"$@\" ;; esac");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "mute-c++").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: cannot ask '" + compiler + "' which archiver it uses\n"
                                                                        "hint: set CXX to a compiler that answers -print-prog-name=ar\n"),
              std::string::npos)
        << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "obj"));
}

TEST_F(CliE2ETest, BuildReportsATargetNameTheProjectLacks)
{
    writeFile("scrap.toml", TwoExecutablesManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/tool.cpp", MainSource);
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "build", "--target", "tol" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText,
              "error: no target named 'tol' in '" + root + "': app, tool\n"
                                                           "hint: pass one of the targets listed, or omit --target to build them all\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, BuildReportsAnEmptyTargetName)
{
    // An empty value, as an unset shell variable leaves, builds nothing
    // rather than everything.
    writeFile("scrap.toml", TwoExecutablesManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/tool.cpp", MainSource);
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "build", "--target", "" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: no target named '' in '" + root + "': app, tool\n"
                                                        "hint: pass one of the targets listed, or omit --target to build them all\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, BuildKeepsTheDatabaseWhenTheRealCompilerReportsAnError)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", "int main() { return 0 }\n");
    const std::string source = (std::filesystem::canonical(_root) / "src" / "main.cpp").string();

    auto result = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 1) << result.stderrText;
    EXPECT_NE(result.stderrText.find("src/main.cpp:1:"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("error: failed to compile '" + source + "' for 'app'\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(readFile("build/debug/compile_commands.json").find("\"file\": \"src/main.cpp\""), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "bin" / "app"));
}

// --- build: building only what changed -----------------------------------------

/**
 * How many times @p text holds @p part.
 */
[[nodiscard]] static std::size_t occurrences(const std::string& text, std::string_view part)
{
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) {
        ++count;
    }
    return count;
}

TEST_F(CliE2ETest, BuildCompilesAndLinksNothingWhenNothingChanged)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;
    const std::filesystem::path project = _root / "work" / "hello";
    auto first = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;
    const auto built = std::filesystem::last_write_time(project / "build" / "debug" / "bin" / "hello");

    auto again = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_TRUE(again.exitedNormally) << again.stderrText;
    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("Compiling"), std::string::npos) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("Linking"), std::string::npos) << again.stderrText;
    EXPECT_NE(again.stderrText.find("Finished debug build\n"), std::string::npos) << again.stderrText;
    EXPECT_EQ(std::filesystem::last_write_time(project / "build" / "debug" / "bin" / "hello"), built);

    auto ran = runScrap({ "run" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_TRUE(ran.exitedNormally) << ran.stderrText;
    EXPECT_EQ(ran.exitCode, 0) << ran.stderrText;
    EXPECT_EQ(ran.stderrText.find("Compiling"), std::string::npos) << ran.stderrText;
    EXPECT_EQ(ran.stderrText.find("Linking"), std::string::npos) << ran.stderrText;
    EXPECT_EQ(ran.stdoutText, "Hello, world!\n");
}

TEST_F(CliE2ETest, BuildCompilesAgainOnlyTheSourcesAChangeReaches)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n");
    writeFile("include/greeting.h", "inline int greeting() { return 1; }\n");
    writeFile("src/main.cpp", "#include \"greeting.h\"\nint other();\nint main() { return greeting() + other() == 3 ? 0 : 1; }\n");
    writeFile("src/other.cpp", "int other() { return 2; }\n");
    auto first = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;

    writeFile("src/other.cpp", "int other() { return 2 + 0; }\n");
    auto afterSource = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_EQ(afterSource.exitCode, 0) << afterSource.stderrText;
    EXPECT_EQ(occurrences(afterSource.stderrText, "Compiling"), 1) << afterSource.stderrText;
    EXPECT_NE(afterSource.stderrText.find("Compiling app (src/other.cpp)\n"), std::string::npos) << afterSource.stderrText;
    EXPECT_NE(afterSource.stderrText.find("Linking app (build/debug/bin/app)\n"), std::string::npos) << afterSource.stderrText;

    writeFile("include/greeting.h", "inline int greeting() { return 1 + 0; }\n");
    auto afterHeader = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_EQ(afterHeader.exitCode, 0) << afterHeader.stderrText;
    EXPECT_EQ(occurrences(afterHeader.stderrText, "Compiling"), 1) << afterHeader.stderrText;
    EXPECT_NE(afterHeader.stderrText.find("Compiling app (src/main.cpp)\n"), std::string::npos) << afterHeader.stderrText;
}

TEST_F(CliE2ETest, BuildCompilesTheExecutableAgainWhenItsLibrarysPublicHeaderChanges)
{
    writeFile("scrap.toml", std::string{ LibraryAndExecutableManifest } + "\n[lib.public]\ninclude-dirs = [\"core-include\"]\n");
    writeFile("core-include/core.h", "int answer();\ninline int offset() { return 0; }\n");
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    writeFile("src/main.cpp", "#include \"core.h\"\nint main() { return answer() + offset() == 42 ? 0 : 1; }\n");
    auto first = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;

    writeFile("core-include/core.h", "int answer();\ninline int offset() { return 0 + 0; }\n");
    auto again = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(occurrences(again.stderrText, "Compiling"), 1) << again.stderrText;
    EXPECT_NE(again.stderrText.find("Compiling app (src/main.cpp)\n"), std::string::npos) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("Archiving"), std::string::npos) << again.stderrText;
}

TEST_F(CliE2ETest, BuildCompilesAgainAHeaderAppearingWhereItIsFoundFirst)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n");
    writeFile("include/value.h", "inline int value() { return 1; }\n");
    writeFile("src/main.cpp", "#include \"value.h\"\nint main() { return value(); }\n");
    auto first = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;

    writeFile("src/value.h", "inline int value() { return 0; }\n");
    auto again = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_NE(again.stderrText.find("Compiling app (src/main.cpp)\n"), std::string::npos) << again.stderrText;
    auto ran = runProgram({ (_root / "build" / "debug" / "bin" / "app").string() }, {}, _root);
    EXPECT_EQ(ran.exitCode, 0);
}

TEST_F(CliE2ETest, BuildCompilesAgainAHeaderAppearingBesideTheHeaderThatNamesIt)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n");
    writeFile("include/lib/a.h", "#include \"b.h\"\ninline int a() { return b(); }\n");
    writeFile("include/b.h", "inline int b() { return 1; }\n");
    writeFile("src/main.cpp", "#include \"lib/a.h\"\nint main() { return a(); }\n");
    auto first = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;

    writeFile("include/lib/b.h", "inline int b() { return 0; }\n");
    auto again = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_NE(again.stderrText.find("Compiling app (src/main.cpp)\n"), std::string::npos) << again.stderrText;
    auto ran = runProgram({ (_root / "build" / "debug" / "bin" / "app").string() }, {}, _root);
    EXPECT_EQ(ran.exitCode, 0);
}

TEST_F(CliE2ETest, BuildCompilesNothingForAHeaderAppearingWhereNothingLooksForIt)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n");
    writeFile("include/lib/a.h", "#include \"b.h\"\ninline int a() { return b(); }\n");
    writeFile("include/b.h", "inline int b() { return 0; }\n");
    writeFile("src/main.cpp", "#include \"lib/a.h\"\nint main() { return a(); }\n");
    auto first = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;

    writeFile("src/b.h", "inline int b() { return 1; }\n");
    auto again = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(occurrences(again.stderrText, "Compiling"), 0) << again.stderrText;
}

TEST_F(CliE2ETest, BuildCompilesAgainWhenTheCompileFlagsChange)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;
    const std::filesystem::path project = _root / "work" / "hello";
    auto first = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;

    writeFile("work/hello/scrap.toml",
              readFile("work/hello/scrap.toml") + "\n[[bin]]\nname = \"hello\"\nsrc = \"src/main.cpp\"\ncompile-flags = [\"-DCHANGED_FLAG\"]\n");
    auto again = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_NE(again.stderrText.find("Compiling hello (src/main.cpp)\n"), std::string::npos) << again.stderrText;
    EXPECT_NE(readFile("work/hello/build/debug/compile_commands.json").find("\"-DCHANGED_FLAG\""), std::string::npos);
}

TEST_F(CliE2ETest, BuildCompilesEverythingAgainWithoutItsRecords)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;
    const std::filesystem::path project = _root / "work" / "hello";
    auto first = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;

    std::filesystem::remove_all(project / "build" / "debug" / "records");
    auto removed = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_EQ(removed.exitCode, 0) << removed.stderrText;
    EXPECT_NE(removed.stderrText.find("Compiling hello (src/main.cpp)\n"), std::string::npos) << removed.stderrText;
    EXPECT_NE(removed.stderrText.find("Linking hello (build/debug/bin/hello)\n"), std::string::npos) << removed.stderrText;

    writeFile("work/hello/build/debug/records/obj/hello/src/main.cpp.o", "broken\n");
    writeFile("work/hello/build/debug/records/bin/hello", "broken\n");
    auto broken = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_EQ(broken.exitCode, 0) << broken.stderrText;
    EXPECT_NE(broken.stderrText.find("Compiling hello (src/main.cpp)\n"), std::string::npos) << broken.stderrText;
    EXPECT_NE(broken.stderrText.find("Linking hello (build/debug/bin/hello)\n"), std::string::npos) << broken.stderrText;
}

// --- run: building and starting the executable ---------------------------------

TEST_F(CliE2ETest, RunBuildsAndRunsANewProject)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;
    const std::filesystem::path project = _root / "work" / "hello";

    auto result = runScrap({ "run" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "Hello, world!\n");
    EXPECT_NE(result.stderrText.find("Finished debug build\n     Running hello (build/debug/bin/hello)\n"), std::string::npos)
        << result.stderrText;
}

TEST_F(CliE2ETest, RunBuildsAndRunsTheReleaseBuild)
{
    // A debug build already in place is not what runs.
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", ProfileSource);
    auto debug = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(debug.exitCode, 0) << debug.stderrText;

    auto result = runScrap({ "run", "--release" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "release\n");
    EXPECT_NE(result.stderrText.find("Finished release build\n     Running app (build/release/bin/app)\n"), std::string::npos)
        << result.stderrText;
}

TEST_F(CliE2ETest, HelpForRunDescribesTheReleaseProfile)
{
    auto result = runScrap({ "help", "run" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_NE(result.stdoutText.find("--release"), std::string::npos) << result.stdoutText;
    EXPECT_NE(result.stdoutText.find("Build and run with the release profile\n"), std::string::npos) << result.stdoutText;
}

TEST_F(CliE2ETest, RunPassesTheArgumentsAfterTheSeparator)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp",
              "#include <cstdio>\n"
              "int main(int argc, char** argv) { for (int i = 1; i < argc; ++i) std::printf(\"[%s]\", argv[i]); return 0; }\n");

    auto result = runScrap({ "run", "--", "alpha", "beta", "", "--help" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "[alpha][beta][][--help]");
}

TEST_F(CliE2ETest, RunReturnsTheExitCodeOfTheProgram)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", "#include <cstdlib>\nint main(int, char** argv) { return std::atoi(argv[1]); }\n");

    for (const char* code : { "0", "3", "42" }) {
        auto result = runScrap({ "run", "--", code }, { realCompiler() }, _root, BuildTimeout);

        ASSERT_TRUE(result.exitedNormally) << result.stderrText;
        EXPECT_EQ(result.exitCode, std::atoi(code)) << result.stderrText;
    }
}

TEST_F(CliE2ETest, RunReportsASignalAsAShellDoes)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", "#include <csignal>\nint main() { std::raise(SIGTERM); return 0; }\n");

    auto result = runScrap({ "run" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 128 + SIGTERM) << result.stderrText;
}

TEST_F(CliE2ETest, RunEndsByTheInterruptThatStoppedTheProgram)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", "#include <csignal>\nint main() { std::raise(SIGINT); return 0; }\n");

    auto result = runScrap({ "run" }, { realCompiler() }, _root, BuildTimeout);

    EXPECT_FALSE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.signal, SIGINT) << result.stderrText;
}

TEST_F(CliE2ETest, RunEndsByTheQuitThatStoppedTheProgram)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", "#include <csignal>\nint main() { std::raise(SIGQUIT); return 0; }\n");

    auto result = runScrap({ "run" }, { realCompiler() }, _root, BuildTimeout);

    EXPECT_FALSE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.signal, SIGQUIT) << result.stderrText;
}

TEST_F(CliE2ETest, RunDoesNotStartAProgramThatFailedToBuild)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", "#include <cstdio>\nint main() { std::puts(\"built before\"); return 0; }\n");
    auto first = runScrap({ "run" }, { realCompiler() }, _root, BuildTimeout);
    ASSERT_EQ(first.stdoutText, "built before\n") << first.stderrText;
    writeFile("src/main.cpp", "int main() { return 0 }\n");

    auto result = runScrap({ "run" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 101) << result.stderrText;
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: failed to compile '"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("Running"), std::string::npos) << result.stderrText;
    // The executable of the build before is left in place, as make leaves it.
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "debug" / "bin" / "app"));
}

TEST_F(CliE2ETest, RunStartsTheProgramInTheWorkingDirectory)
{
    // Run from outside any project, so the project can only come from the path.
    if (insideAProject(std::filesystem::canonical(_root))) {
        GTEST_SKIP() << "the temp location is inside a scrap project";
    }
    writeFile("app/scrap.toml", ValidManifest);
    writeFile("app/src/main.cpp",
              "#include <cstdio>\n#include <filesystem>\n"
              "int main() { std::fputs(std::filesystem::current_path().c_str(), stdout); return 0; }\n");
    std::filesystem::create_directories(_root / "elsewhere");

    auto result = runScrap({ "run", "../app" }, { realCompiler() }, _root / "elsewhere", BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(std::filesystem::canonical(result.stdoutText), std::filesystem::canonical(_root / "elsewhere"));
}

TEST_F(CliE2ETest, RunReportsAProjectWithNoExecutable)
{
    writeFile("scrap.toml", ManifestWithoutTargets);
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "run" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText,
              "error: no executable to run in '" + root + "'\n"
                                                          "hint: add a [[bin]] section to scrap.toml, or create src/main.cpp\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, RunReportsALibraryOnlyProject)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"core\"\n");
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "run" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText,
              "error: no executable to run in '" + root + "'\n"
                                                          "hint: add a [[bin]] section to scrap.toml, or create src/main.cpp\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, RunReportsAProjectWithNoExecutableWhateverItIsAskedFor)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"core\"\n");
    writeFile("src/core.cpp", "int answer() { return 42; }\n");
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "run", "--bin", "core" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: no executable to run in '" + root + "'\n"
                                                          "hint: add a [[bin]] section to scrap.toml, or create src/main.cpp\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, BuildReportsATargetNameInAProjectWithNoTargets)
{
    writeFile("scrap.toml", ManifestWithoutTargets);
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "build", "--target", "app" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: no target named 'app' in '" + root + "'\n"
                                                           "hint: omit --target, since scrap.toml declares no targets\n");
}

TEST_F(CliE2ETest, RunReportsAProjectWithMoreThanOneExecutable)
{
    writeFile("scrap.toml",
              "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n"
              "[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
              "[[bin]]\nname = \"tool\"\nsrc = \"src/tool.cpp\"\n");
    writeFile("src/main.cpp", MainSource);
    writeFile("src/tool.cpp", MainSource);
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "run" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText,
              "error: more than one executable to run in '" + root + "': app, tool\n"
                                                                     "hint: pass --bin with one of them\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, RunStartsTheExecutableNamedByBin)
{
    writeFile("scrap.toml", TwoExecutablesManifest);
    writeFile("src/main.cpp", "#include <cstdio>\nint main() { std::puts(\"app\"); return 0; }\n");
    writeFile("src/tool.cpp", "#include <cstdio>\nint main() { std::puts(\"tool\"); return 0; }\n");

    auto result = runScrap({ "run", "--bin", "tool" }, { realCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "tool\n");
    EXPECT_NE(result.stderrText.find("     Running tool (build/debug/bin/tool)\n"), std::string::npos) << result.stderrText;
    // Only what the executable needs is built.
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "bin" / "app"));
}

TEST_F(CliE2ETest, RunReportsAnExecutableNameTheProjectLacks)
{
    writeFile("scrap.toml",
              "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n"
              "[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
              "[[lib]]\nname = \"mylib\"\nsrc = \"src/lib.cpp\"\n");
    writeFile("src/main.cpp", MainSource);
    writeFile("src/lib.cpp", "int answer() { return 42; }\n");
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "run", "--bin", "mylib" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText,
              "error: no executable named 'mylib' in '" + root + "': app\n"
                                                                 "hint: pass one of the executables listed\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, RunReportsAnEmptyExecutableName)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    const std::string root = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "run", "--bin", "" }, { dummyCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: no executable named '' in '" + root + "': app\n"
                                                            "hint: pass one of the executables listed\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, RunOutsideAProject)
{
    if (insideAProject(std::filesystem::canonical(_root))) {
        GTEST_SKIP() << "the temp location is inside a scrap project";
    }
    const std::string searched = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "run" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: could not find scrap.toml in '" + searched + "' or any parent directory\n"), std::string::npos)
        << result.stderrText;
}

TEST_F(CliE2ETest, RunRejectsAnEmptyPath)
{
    writeFile("scrap.toml", ValidManifest);

    auto result = runScrap({ "run", "" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: the path argument is empty\n"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildRejectsArgumentsAfterTheSeparator)
{
    writeFile("scrap.toml", ValidManifest);

    auto result = runScrap({ "build", "--", "alpha" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_NE(result.stderrText.find("The following argument was not expected: alpha\n"), std::string::npos) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

// --- commands that use one build directory at once ------------------------------

/**
 * A build waits, and says so, while another command holds the directory of
 * its profile. The time out ends it while it waits.
 */
TEST_F(CliE2ETest, BuildWaitsWhileAnotherCommandUsesItsDirectory)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    const HeldBuildDirectory held{ _root / "build" / "debug" };

    const auto waiting = runScrapUntilStopped({ "build" }, { dummyCompiler() }, _root, std::chrono::seconds{ 1 });

    EXPECT_TRUE(waiting.timedOut) << waiting.stderrText;
    EXPECT_NE(waiting.stderrText.find("Waiting for another scrap command that uses 'build/debug'\n"), std::string::npos) << waiting.stderrText;
    EXPECT_EQ(waiting.stderrText.find("Compiling"), std::string::npos) << waiting.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "compile_commands.json"));
}

TEST_F(CliE2ETest, BuildGoesOnOnceTheOtherCommandEnds)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    std::optional<HeldBuildDirectory> held{ _root / "build" / "debug" };
    ProcessOutput result;

    std::thread building([&] {
        result = runScrap({ "build" }, { dummyCompiler() }, _root);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds{ 500 });
    held.reset();
    building.join();

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Waiting for another scrap command that uses 'build/debug'\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Finished"), std::string::npos) << result.stderrText;
}

/**
 * A build that waited builds the sources as they are when its turn comes.
 */
TEST_F(CliE2ETest, BuildSeesTheSourcesThatChangedWhileItWaited)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/removed.cpp", "int removed() { return 0; }\n");
    std::optional<HeldBuildDirectory> held{ _root / "build" / "debug" };
    ProcessOutput result;

    std::thread building([&] {
        result = runScrap({ "build" }, { realCompiler() }, _root, BuildTimeout);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds{ 1000 });
    std::filesystem::remove(_root / "src" / "removed.cpp");
    writeFile("src/added.cpp", "int added() { return 0; }\n");
    writeFile("src/main.cpp", "int added();\nint main() { return added(); }\n");
    held.reset();
    building.join();

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Waiting for another scrap command"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, BuildDoesNotWaitForTheOtherProfile)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    const HeldBuildDirectory held{ _root / "build" / "debug" };

    const auto result = runScrap({ "build", "--release" }, { dummyCompiler() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("Waiting"), std::string::npos) << result.stderrText;
}

/**
 * The program a run starts may go on for long, so others go on while it
 * runs. The alarm ends a program that waits for its own run.
 */
TEST_F(CliE2ETest, RunLeavesTheBuildDirectoryWhileTheProgramRuns)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp",
              "#include <fcntl.h>\n"
              "#include <sys/file.h>\n"
              "#include <unistd.h>\n"
              "int main()\n"
              "{\n"
              "    ::alarm(10);\n"
              "    const int file = ::open(\"build/debug/.scrap-lock\", O_RDWR);\n"
              "    return ((file >= 0) && (::flock(file, LOCK_EX) == 0)) ? 0 : 3;\n"
              "}\n");

    const auto result = runScrap({ "run" }, { realCompiler() }, _root, BuildTimeout);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
}

TEST_F(CliE2ETest, CleanWaitsWhileABuildOfAnyProfileRuns)
{
    for (const std::string profile : { "debug", "release" }) {
        SCOPED_TRACE(profile);
        writeFile("scrap.toml", ValidManifest);
        writeFile("build/" + profile + "/kept.txt", "written by the build\n");
        const HeldBuildDirectory held{ _root / "build" / profile };

        const auto waiting = runScrapUntilStopped({ "clean" }, {}, _root, std::chrono::seconds{ 1 });

        EXPECT_TRUE(waiting.timedOut) << waiting.stderrText;
        EXPECT_EQ(waiting.stderrText, "Waiting for another scrap command that uses 'build/" + profile + "'\n");
        EXPECT_TRUE(std::filesystem::exists(_root / "build" / profile / "kept.txt"));
    }
}

// --- clean: removing the build directory ---------------------------------------

TEST_F(CliE2ETest, CleanRemovesWhatABuildWrote)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    auto built = runScrap({ "build" }, { dummyCompiler() }, _root);
    ASSERT_EQ(built.exitCode, 0) << built.stderrText;
    ASSERT_TRUE(std::filesystem::is_directory(_root / "build" / "debug"));
    const std::string buildDirectory = (std::filesystem::canonical(_root) / "build").string();

    auto result = runScrap({ "clean" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "Removed '" + buildDirectory + "'\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "src" / "main.cpp"));
}

TEST_F(CliE2ETest, CleanRemovesWhatElseIsInTheBuildDirectory)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("build/other-tool/cache.txt", "written by another tool\n");

    auto result = runScrap({ "clean" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

TEST_F(CliE2ETest, CleanSucceedsWithNothingToRemove)
{
    writeFile("scrap.toml", ValidManifest);
    const std::string buildDirectory = (std::filesystem::canonical(_root) / "build").string();

    auto result = runScrap({ "clean" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "Nothing to remove at '" + buildDirectory + "'\n");
}

TEST_F(CliE2ETest, CleanTakesAPathRelativeToTheWorkingDirectory)
{
    // Run from outside any project, so success can only come from the path.
    if (insideAProject(std::filesystem::canonical(_root))) {
        GTEST_SKIP() << "the temp location is inside a scrap project";
    }
    writeFile("app/scrap.toml", ValidManifest);
    writeFile("app/build/debug/compile_commands.json", "[]\n");
    std::filesystem::create_directories(_root / "elsewhere");

    auto result = runScrap({ "clean", "../app" }, {}, _root / "elsewhere");

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_FALSE(std::filesystem::exists(_root / "app" / "build"));
}

TEST_F(CliE2ETest, CleanFindsTheProjectAboveTheWorkingDirectory)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("build/debug/compile_commands.json", "[]\n");
    std::filesystem::create_directories(_root / "src" / "detail");

    auto result = runScrap({ "clean" }, {}, _root / "src" / "detail");

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
    EXPECT_TRUE(std::filesystem::is_directory(_root / "src" / "detail"));
}

TEST_F(CliE2ETest, CleanOutsideAProject)
{
    if (insideAProject(std::filesystem::canonical(_root))) {
        GTEST_SKIP() << "the temp location is inside a scrap project";
    }
    writeFile("build/kept.txt", "not a project's\n");
    const std::string searched = std::filesystem::canonical(_root).string();

    auto result = runScrap({ "clean" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: could not find scrap.toml in '" + searched + "' or any parent directory\n"), std::string::npos)
        << result.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "build" / "kept.txt"));
}

TEST_F(CliE2ETest, CleanRejectsAnEmptyPath)
{
    // Inside a project, so reading the empty path as the working directory would remove it.
    writeFile("scrap.toml", ValidManifest);
    writeFile("build/debug/compile_commands.json", "[]\n");

    auto result = runScrap({ "clean", "" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: the path argument is empty\n"), std::string::npos) << result.stderrText;
    EXPECT_TRUE(std::filesystem::is_directory(_root / "build"));
}

TEST_F(CliE2ETest, CleanRemovesALinkWithoutFollowingIt)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("elsewhere/kept.txt", "kept\n");
    std::filesystem::create_directory_symlink(_root / "elsewhere", _root / "build");

    auto result = runScrap({ "clean" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    std::error_code ec;
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::symlink_status(_root / "build", ec)));
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "elsewhere" / "kept.txt"));
}

TEST_F(CliE2ETest, CleanLeavesAFileWhereTheBuildDirectoryBelongs)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("build", "a file of the user's\n");
    const std::string buildPath = (std::filesystem::canonical(_root) / "build").string();

    auto result = runScrap({ "clean" }, {}, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText,
              "error: '" + buildPath + "' is not a directory\n"
                                       "hint: check what is already at that path\n");
    EXPECT_EQ(readFile("build"), "a file of the user's\n");
}

// --- new: creating a project ---------------------------------------------------

TEST_F(CliE2ETest, NewCreatesAProject)
{
    std::filesystem::create_directories(_root / "work");
    const std::string project = (std::filesystem::canonical(_root / "work") / "hello").string();

    auto result = runScrap({ "new", "hello" }, {}, _root / "work");

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "Created project 'hello' at '" + project + "'\n");
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "work" / "hello" / "scrap.toml"));
    EXPECT_TRUE(std::filesystem::is_regular_file(_root / "work" / "hello" / "src" / "main.cpp"));
}

TEST_F(CliE2ETest, NewProjectLoadsInBuild)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;

    auto result = runScrap({ "build" }, { dummyCompiler() }, _root / "work" / "hello");

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
}

TEST_F(CliE2ETest, NewLeavesAnExistingDirectoryUntouched)
{
    writeFile("work/hello/marker.txt", "keep me\n");
    const std::string project = (std::filesystem::canonical(_root / "work") / "hello").string();

    auto result = runScrap({ "new", "hello" }, {}, _root / "work");

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    EXPECT_NE(result.stderrText.find("error: '" + project + "' already exists\n"), std::string::npos) << result.stderrText;
    std::ifstream marker(_root / "work" / "hello" / "marker.txt", std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(marker), std::istreambuf_iterator<char>()), "keep me\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "work" / "hello" / "scrap.toml"));
}

TEST_F(CliE2ETest, NewRejectsNamesItCannotUse)
{
    std::filesystem::create_directories(_root / "work");

    for (const char* name : { "", "../x", "a/b" }) {
        auto result = runScrap({ "new", name }, {}, _root / "work");

        ASSERT_TRUE(result.exitedNormally) << name;
        EXPECT_EQ(result.exitCode, 1) << name;
        EXPECT_TRUE(result.stdoutText.empty()) << name << ": " << result.stdoutText;
        EXPECT_NE(result.stderrText.find("error: "), std::string::npos) << name << ": " << result.stderrText;
        EXPECT_NE(result.stderrText.find("\nhint: use up to 64 letters, digits, '-' and '_', starting with a letter\n"), std::string::npos)
            << name << ": " << result.stderrText;
    }
    EXPECT_TRUE(std::filesystem::is_empty(_root / "work"));
    EXPECT_FALSE(std::filesystem::exists(_root / "x"));
}

/**
 * A selected toolchain is kept in config.toml for later commands; a family
 * alone is kept as its newest installed version; one that is not installed
 * is refused and leaves the default as it was; unselect removes it.
 */
TEST_F(CliE2ETest, SelectsAndUnselectsTheGlobalDefault)
{
    installToolchain("gcc", "15.1.0");
    installToolchain("gcc", "15.2.0");

    auto exact = runScrap({ "toolchain", "select", "gcc@15.1.0" }, {}, _root);
    ASSERT_TRUE(exact.exitedNormally);
    EXPECT_EQ(exact.exitCode, 0) << exact.stderrText;
    EXPECT_TRUE(exact.stdoutText.empty()) << exact.stdoutText;
    EXPECT_EQ(exact.stderrText, "Selected 'gcc@15.1.0' as the global default\n");
    EXPECT_NE(readFile("config.toml").find("toolchain = 'gcc@15.1.0'"), std::string::npos) << readFile("config.toml");

    auto family = runScrap({ "toolchain", "select", "gcc" }, {}, _root);
    EXPECT_EQ(family.exitCode, 0) << family.stderrText;
    EXPECT_EQ(family.stderrText, "Selected 'gcc@15.2.0' as the global default\n");

    auto missing = runScrap({ "toolchain", "select", "gcc@14" }, {}, _root);
    EXPECT_EQ(missing.exitCode, 1);
    EXPECT_EQ(missing.stderrText, "error: toolchain 'gcc@14' is not installed\nhint: run 'scrap toolchain install gcc@14'\n");
    EXPECT_NE(readFile("config.toml").find("toolchain = 'gcc@15.2.0'"), std::string::npos) << readFile("config.toml");

    auto unselect = runScrap({ "toolchain", "unselect" }, {}, _root);
    EXPECT_EQ(unselect.exitCode, 0) << unselect.stderrText;
    EXPECT_EQ(unselect.stderrText, "Unselected 'gcc@15.2.0'; no toolchain is selected globally\n");
    EXPECT_EQ(readFile("config.toml").find("toolchain"), std::string::npos) << readFile("config.toml");

    auto again = runScrap({ "toolchain", "unselect" }, {}, _root);
    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(again.stderrText, "No toolchain is selected globally\n");
}

/**
 * The word system selects the compiler found on the system, installed or
 * not.
 */
TEST_F(CliE2ETest, SelectsTheSystemCompiler)
{
    auto result = runScrap({ "toolchain", "select", "system" }, {}, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText, "Selected 'system' as the global default\n");
    EXPECT_NE(readFile("config.toml").find("toolchain = 'system'"), std::string::npos) << readFile("config.toml");
}

/**
 * Text that is not a specifier is refused with its reason, and nothing is
 * written.
 */
TEST_F(CliE2ETest, SelectRefusesTextThatIsNotASpecifier)
{
    auto result = runScrap({ "toolchain", "select", "gcc@" }, {}, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: 'gcc@' is not a toolchain specifier: it names no version after '@'\n"
              "hint: write it as <family>[@<version>], such as 'gcc@15', or as system\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "config.toml"));
}

/**
 * A config.toml that cannot be read is pointed at as a compiler points at a
 * fault, and is not written over, so what it holds is not lost.
 */
TEST_F(CliE2ETest, SelectLeavesAConfigItCannotReadAsItIs)
{
    installToolchain("gcc", "15.2.0");
    writeFile("config.toml", "[defaults]\ntoolchain = 15\n");
    const std::string config = (_root / "config.toml").string();

    for (const std::vector<std::string>& args : { std::vector<std::string>{ "toolchain", "select", "gcc" }, std::vector<std::string>{ "toolchain", "unselect" } }) {
        auto result = runScrap(args, {}, _root);

        EXPECT_EQ(result.exitCode, 1) << args.back();
        EXPECT_EQ(result.stderrText,
                  config + ":2:13: error: defaults.toolchain: must be a string\n"
                           "hint: fix the file, or remove it to clear the settings it holds\n")
            << args.back();
        EXPECT_EQ(readFile("config.toml"), "[defaults]\ntoolchain = 15\n") << args.back();
    }
}

/**
 * Without SCRAP_HOME and HOME there is nowhere to keep a default, which the
 * toolchain commands report.
 */
TEST_F(CliE2ETest, ToolchainCommandsNeedSomewhereToKeepToolchains)
{
    for (const std::vector<std::string>& args : { std::vector<std::string>{ "toolchain", "select", "system" }, std::vector<std::string>{ "toolchain", "unselect" } }) {
        auto result = runScrap(args, { "SCRAP_HOME=" }, _root);

        EXPECT_EQ(result.exitCode, 1) << args.back();
        EXPECT_EQ(result.stderrText,
                  "error: cannot tell where to keep toolchains: SCRAP_HOME and HOME are both unset\n"
                  "hint: set SCRAP_HOME to the directory to keep them in, and run the command again\n")
            << args.back();
    }
    EXPECT_FALSE(std::filesystem::exists(_root / "config.toml"));
}

/**
 * The toolchain a build uses comes from SCRAP_TOOLCHAIN, then the project's
 * [toolchain] name, then the global default, and the build says which; the
 * same installed toolchain serves another project too.
 */
TEST_F(CliE2ETest, BuildUsesTheToolchainChosenFirst)
{
    installWorkingToolchain("gcc", "15.1.0");
    installWorkingToolchain("gcc", "15.2.0");
    ASSERT_EQ(runScrap({ "toolchain", "select", "gcc@15.1.0" }, {}, _root).exitCode, 0);
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);
    const std::filesystem::path hello = _root / "hello";

    auto global = runScrap({ "build" }, {}, hello, BuildTimeout);
    EXPECT_EQ(global.exitCode, 0) << global.stderrText;
    EXPECT_NE(global.stderrText.find("Using the toolchain 'gcc@15.1.0' (from the global default)\n"), std::string::npos) << global.stderrText;
    EXPECT_TRUE(compilersUsed().ends_with("gcc@15.1.0\n")) << compilersUsed();

    writeFile("hello/scrap.toml", std::string{ ValidManifest } + "[toolchain]\nname = \"gcc@15.2.0\"\n");
    auto project = runScrap({ "build" }, {}, hello, BuildTimeout);
    EXPECT_EQ(project.exitCode, 0) << project.stderrText;
    EXPECT_NE(project.stderrText.find("Using the toolchain 'gcc@15.2.0' (from scrap.toml)\n"), std::string::npos) << project.stderrText;
    EXPECT_TRUE(compilersUsed().ends_with("gcc@15.2.0\n")) << compilersUsed();

    auto variable = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=gcc@15.1.0" }, hello, BuildTimeout);
    EXPECT_EQ(variable.exitCode, 0) << variable.stderrText;
    EXPECT_NE(variable.stderrText.find("Using the toolchain 'gcc@15.1.0' (from SCRAP_TOOLCHAIN, overriding scrap.toml)\n"), std::string::npos)
        << variable.stderrText;
    EXPECT_TRUE(compilersUsed().ends_with("gcc@15.1.0\n")) << compilersUsed();

    writeFile("other/scrap.toml", ValidManifest);
    writeFile("other/src/main.cpp", MainSource);
    auto other = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=gcc@15.2.0" }, _root / "other", BuildTimeout);
    EXPECT_EQ(other.exitCode, 0) << other.stderrText;
    EXPECT_NE(other.stderrText.find("Using the toolchain 'gcc@15.2.0' (from SCRAP_TOOLCHAIN)\n"), std::string::npos) << other.stderrText;
}

/**
 * An executable built with an installed toolchain is linked to search the
 * toolchain's runtime library directory at run time.
 */
TEST_F(CliE2ETest, BuildEmbedsTheRuntimeLibraryDirectoryOfTheToolchain)
{
    installWorkingToolchain("gcc", "15.2.0");
    recordRuntimeLibraryDirectory("gcc", "15.2.0", "lib64");
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);

    auto result = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=gcc@15.2.0" }, _root / "hello", BuildTimeout);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string arguments = readFile("compiler-arguments");
    const std::string embedding = "-Xlinker\n-rpath\n-Xlinker\n";
    const auto at = arguments.find(embedding);
    ASSERT_NE(at, std::string::npos) << arguments;
    const auto start = at + embedding.size();
    const std::string directory = arguments.substr(start, arguments.find('\n', start) - start);
    EXPECT_TRUE(directory.ends_with("/lib64")) << directory;
    EXPECT_NE(directory.find("toolchains/gcc/15.2.0/"), std::string::npos) << directory;
    EXPECT_TRUE(std::filesystem::path{ directory }.is_absolute()) << directory;
}

/**
 * The arguments the record of an installed toolchain names are given to
 * its compiler: the compile ones to each compile, the link ones to each
 * link.
 */
TEST_F(CliE2ETest, BuildGivesTheCompilerTheArgumentsTheToolchainRecords)
{
    installWorkingToolchain("llvm", "22.1.8");
    recordToolchainArguments("llvm", "22.1.8", "-DSCRAP_RECORDED_COMPILE_ARGUMENT", "-Wl,-rpath,/scrap-recorded-link-argument");
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);

    auto result = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=llvm@22.1.8" }, _root / "hello", BuildTimeout);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string arguments = readFile("compiler-arguments");
    // Only a compile selects a standard, so its arguments start there.
    const auto compile = arguments.find("-std=");
    ASSERT_NE(compile, std::string::npos) << arguments;
    const auto given = arguments.find("-DSCRAP_RECORDED_COMPILE_ARGUMENT\n", compile);
    const auto compileOnly = arguments.find("\n-c\n", compile);
    const auto link = arguments.find("-Wl,-rpath,/scrap-recorded-link-argument\n");
    ASSERT_NE(given, std::string::npos) << arguments;
    ASSERT_NE(link, std::string::npos) << arguments;
    EXPECT_LT(given, compileOnly) << arguments;
    EXPECT_LT(compileOnly, link) << arguments;
    EXPECT_EQ(arguments.find("-DSCRAP_RECORDED_COMPILE_ARGUMENT\n", given + 1), std::string::npos) << arguments;
}

/**
 * An LLVM installed by an earlier scrap has a record that says nothing of
 * how to build with its libc++, so a build asks for it to be installed
 * again rather than linking with it in part.
 */
TEST_F(CliE2ETest, BuildAsksToInstallAgainAnLlvmInstalledByAnEarlierScrap)
{
    installWorkingToolchain("llvm", "22.1.8");
    for (const char* host : { "linux-x86_64", "linux-aarch64", "darwin-x86_64", "darwin-aarch64" }) {
        const std::string toolchain = std::string{ "toolchains/llvm/22.1.8/" } + host;
        writeFile(toolchain + "/lib/libc++.so.1", "");
        writeFile(toolchain + "/lib/libc++.1.dylib", "");
        writeFile(toolchain + "/.scrap-toolchain.toml", "compiler = 'bin/g++'\nruntime-library-dirs = ['lib']\n");
    }
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);

    auto result = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=llvm@22.1.8" }, _root / "hello", BuildTimeout);

    EXPECT_EQ(result.exitCode, 1) << result.stderrText;
    EXPECT_NE(result.stderrText.find("was written by an earlier scrap"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("hint: run 'scrap toolchain install --force llvm@22.1.8'\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(compilersUsed(), "");
}

/**
 * On macOS the compiler of an installed toolchain is pointed at the SDK
 * xcrun names, unless SDKROOT names one, which the compiler reads itself.
 * Elsewhere it is given no SDK.
 */
TEST_F(CliE2ETest, BuildPointsAnInstalledToolchainAtTheMacOsSdk)
{
    installWorkingToolchain("llvm", "22.1.8");
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);

    auto result = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=llvm@22.1.8" }, _root / "hello", BuildTimeout);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string arguments = readFile("compiler-arguments");
#if defined(__APPLE__)
    const std::string option = "-isysroot\n";
    ASSERT_NE(arguments.find(option), std::string::npos) << arguments;
    const auto start = arguments.find(option) + option.size();
    const std::filesystem::path sdk = arguments.substr(start, arguments.find('\n', start) - start);
    EXPECT_TRUE(std::filesystem::is_directory(sdk)) << sdk;

    writeFile("compiler-arguments", "");
    auto named = runScrap({ "build", "--release" }, { "SCRAP_TOOLCHAIN=llvm@22.1.8", "SDKROOT=" + sdk.string() }, _root / "hello", BuildTimeout);
    EXPECT_EQ(named.exitCode, 0) << named.stderrText;
    EXPECT_NE(readFile("compiler-arguments").find("-c\n"), std::string::npos);
    EXPECT_EQ(readFile("compiler-arguments").find("-isysroot"), std::string::npos);

    // The same compiler, taken as the system's, finds the SDK itself. Its
    // commands are those of the build before, so that build is removed.
    writeFile("compiler-arguments", "");
    std::filesystem::remove_all(_root / "hello" / "build");
    const std::filesystem::path compiler = _root / "toolchains/llvm/22.1.8/darwin-aarch64/bin/g++";
    auto system = runScrap({ "build", "--release" }, { "SCRAP_TOOLCHAIN=system", "CXX=" + compiler.string() }, _root / "hello", BuildTimeout);
    EXPECT_EQ(system.exitCode, 0) << system.stderrText;
    EXPECT_NE(readFile("compiler-arguments").find("-c\n"), std::string::npos);
    EXPECT_EQ(readFile("compiler-arguments").find("-isysroot"), std::string::npos);
#else
    EXPECT_EQ(arguments.find("-isysroot"), std::string::npos) << arguments;
#endif
}

/**
 * system chooses the compiler the system provides over the global default,
 * and the build says where system was named.
 */
TEST_F(CliE2ETest, BuildUsesTheSystemCompilerWhenSystemIsChosen)
{
    installWorkingToolchain("gcc", "15.2.0");
    ASSERT_EQ(runScrap({ "toolchain", "select", "gcc" }, {}, _root).exitCode, 0);
    writeFile("hello/scrap.toml", std::string{ ValidManifest } + "[toolchain]\nname = \"system\"\n");
    writeFile("hello/src/main.cpp", MainSource);

    auto project = runScrap({ "build" }, { realCompiler() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(project.exitCode, 0) << project.stderrText;
    EXPECT_NE(project.stderrText.find("' (from CXX, as system from scrap.toml)\n"), std::string::npos) << project.stderrText;
    EXPECT_EQ(compilersUsed(), "");

    ASSERT_EQ(runScrap({ "toolchain", "select", "system" }, {}, _root).exitCode, 0);
    writeFile("hello/scrap.toml", ValidManifest);
    auto global = runScrap({ "build" }, { realCompiler() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(global.exitCode, 0) << global.stderrText;
    EXPECT_NE(global.stderrText.find("' (from CXX, as system from the global default)\n"), std::string::npos) << global.stderrText;

    auto variable = runScrap({ "build" }, { realCompiler(), "SCRAP_TOOLCHAIN=system" }, _root / "hello", BuildTimeout);

    EXPECT_EQ(variable.exitCode, 0) << variable.stderrText;
    EXPECT_NE(variable.stderrText.find("' (from CXX, as system from SCRAP_TOOLCHAIN)\n"), std::string::npos) << variable.stderrText;
    EXPECT_EQ(compilersUsed(), "");
}

/**
 * A toolchain that is not installed stops the build before anything is
 * compiled, with the command that installs it; nothing is installed in
 * passing.
 */
TEST_F(CliE2ETest, BuildDoesNotStartWithoutTheToolchainItNames)
{
    writeFile("hello/scrap.toml", std::string{ ValidManifest } + "[toolchain]\nname = \"gcc@15.2.0\"\n");
    writeFile("hello/src/main.cpp", MainSource);

    auto result = runScrap({ "build" }, { realCompiler() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText, "error: toolchain 'gcc@15.2.0' is not installed\nhint: run 'scrap toolchain install gcc@15.2.0'\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "hello" / "build"));
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains"));
}

/**
 * With nothing chosen and no compiler on the system, an installed toolchain
 * is not used in its place, and the build says how to select one.
 */
TEST_F(CliE2ETest, BuildDoesNotChooseAnInstalledToolchainUnasked)
{
    installWorkingToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "build" }, { "PATH=" + (_root / "empty").string() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: no C++ compiler found\n"
              "hint: select an installed toolchain with 'scrap toolchain select <toolchain>', such as 'gcc@15.2.0'\n");
    EXPECT_EQ(compilersUsed(), "");
}

/**
 * SCRAP_TOOLCHAIN that is neither system nor a specifier is reported.
 */
TEST_F(CliE2ETest, BuildReportsAToolchainVariableItCannotRead)
{
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);

    auto result = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=gcc@15.x" }, _root / "hello", BuildTimeout);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: SCRAP_TOOLCHAIN holds 'gcc@15.x', which is not a toolchain specifier: its version is not numbers joined by dots\n"
              "hint: set it to <family>[@<version>], such as 'gcc@15', or to system, or unset it\n");
}

/**
 * A config.toml that cannot be read stops a build that would read the
 * global default, and no other.
 */
TEST_F(CliE2ETest, BuildReadsTheGlobalDefaultOnlyWhenItNeedsIt)
{
    writeFile("config.toml", "[defaults]\ntoolchain = 15\n");
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);
    const std::string config = (_root / "config.toml").string();

    auto needed = runScrap({ "build" }, { realCompiler() }, _root / "hello", BuildTimeout);
    EXPECT_EQ(needed.exitCode, 1);
    EXPECT_EQ(needed.stderrText,
              config + ":2:13: error: defaults.toolchain: must be a string\n"
                       "hint: fix the file, or remove it to clear the settings it holds\n");

    auto passedOver = runScrap({ "build" }, { realCompiler(), "SCRAP_TOOLCHAIN=system" }, _root / "hello", BuildTimeout);
    EXPECT_EQ(passedOver.exitCode, 0) << passedOver.stderrText;
}

namespace {

/**
 * What toolchain install reads and fetches: an index, and the ingots it
 * offers, served from a server on this machine.
 */
struct ToolchainOffer {
    std::string version = {};
    std::string status = "active";
    std::string ingot = {};               ///< What the server sends.
    std::string declaredSha256 = {};      ///< The index's value; that of the ingot when empty.
    std::string extraToolchainKeys = {};  ///< Lines for the toolchain, such as min_scrap_version.
    std::string extraIngotKeys = {};      ///< Lines for the ingot, such as glibc_version.
    bool hasIngot = true;
    bool inRegistry = false;                 ///< Keep the ingot in a registry that asks for a token, rather than at a URL.
    std::function<void()> whenFetched = {};  ///< Runs as the ingot is fetched from its URL.
};

constexpr std::string_view IndexPath = "/index.toml";

std::string hostPlatform()
{
#if defined(__APPLE__)
    return "darwin";
#else
    return "linux";
#endif
}

std::string hostArch()
{
#if defined(__aarch64__)
    return "aarch64";
#else
    return "x86_64";
#endif
}

std::string hostDirectoryName()
{
    return hostPlatform() + "-" + hostArch();
}

std::string sha256Of(const std::string_view bytes)
{
    scrap::Digest::Sha256 digest;
    digest.update(bytes);
    return digest.hexDigest();
}

/** An ingot that holds a compiler whose content tells it apart. */
std::string compilerIngot(const std::string_view content = "compiler")
{
    return scrap::TestSupport::storedXz(scrap::TestTar::fileEntry("bin/g++", content, 0755) + scrap::TestTar::endMarker());
}

/**
 * A server for one family of toolchains: the index, and the ingots at the URLs
 * it gives.
 */
class ToolchainServer {
public:
    ToolchainServer(const std::string_view family, const std::vector<ToolchainOffer>& offers)
        : _server(std::map<std::string, scrap::TestSupport::HttpTestResponse>{})
    {
        offer(family, offers);
    }

    /** Offer @p offers in place of what the index listed. */
    void offer(const std::string_view family, const std::vector<ToolchainOffer>& offers)
    {
        std::string index = "[index]\nschema_version = 1\n";
        for (const ToolchainOffer& offered : offers) {
            index += "\n[[toolchains]]\nfamily = '" + std::string{ family } + "'\nversion = '" + offered.version + "'\nstatus = '" + offered.status
                     + "'\ncompiler = 'g++'\nlicense = 'MIT'\n" + offered.extraToolchainKeys;
            if (offered.hasIngot) {
                index += "\n[[toolchains.ingots]]\nplatform = '" + hostPlatform() + "'\narch = '" + hostArch() + "'\n";
                index += offered.inRegistry ? keepInRegistry(family, offered) : serveAtUrl(offered);
                index += offered.extraIngotKeys;
            }
        }
        _server.respond(std::string{ IndexPath }, { .status = 200, .headers = {}, .body = std::move(index), .stalls = false });
    }

    /** Make the index unreachable: it answers with a failure. */
    void failIndex()
    {
        _server.respond(std::string{ IndexPath }, { .status = 500, .headers = {}, .body = {}, .stalls = false });
    }

    [[nodiscard]] std::string indexVariable() const
    {
        return "SCRAP_TOOLCHAIN_INDEX=" + _server.url(std::string{ IndexPath });
    }

    /** How many requests have reached the server. */
    [[nodiscard]] std::size_t requests() const
    {
        return _server.requestLines().size();
    }

    /** How many times the ingot of @p version was fetched. */
    [[nodiscard]] std::size_t timesFetched(const std::string_view version) const
    {
        const std::string wanted = " " + ingotPath(version) + " ";
        const std::vector<std::string> lines = _server.requestLines();
        return static_cast<std::size_t>(std::ranges::count_if(lines, [&wanted](const std::string& line) {
            return line.find(wanted) != std::string::npos;
        }));
    }

    /** The digest of the manifest of the ingot of @p version kept in the registry. */
    [[nodiscard]] std::string manifestDigest(const std::string_view version) const
    {
        return _manifestDigests.at(std::string{ version });
    }

    /** Whether the stored ingots were asked for, and never with the token. */
    [[nodiscard]] bool storageServedWithoutTheToken() const
    {
        std::vector<std::string> heads = _server.requestHeads();
        std::erase_if(heads, [](const std::string& head) {
            return ! head.starts_with("GET /storage/");
        });
        return (! heads.empty()) && std::ranges::none_of(heads, [](const std::string& head) {
            return head.find("Authorization") != std::string::npos;
        });
    }

private:
    static constexpr std::string_view RegistryToken = "e2e-token";

    [[nodiscard]] static std::string ingotPath(const std::string_view version)
    {
        return "/ingot-" + std::string{ version };
    }

    /** Serve the ingot at a URL, and give the keys of the index that name it. */
    std::string serveAtUrl(const ToolchainOffer& offered)
    {
        const std::string path = ingotPath(offered.version);
        const std::string sha256 = offered.declaredSha256.empty() ? sha256Of(offered.ingot) : offered.declaredSha256;
        _server.respond(path, { .status = 200, .headers = {}, .body = offered.ingot, .stalls = false, .beforeAnswering = offered.whenFetched });
        return "url = '" + _server.url(path) + "'\nsha256 = '" + sha256 + "'\n";
    }

    /**
     * Keep the ingot in a registry as ghcr.io does: behind an anonymous token,
     * with the layer redirected to storage on another host name for this
     * machine. Give the keys of the index that name it.
     */
    std::string keepInRegistry(const std::string_view family, const ToolchainOffer& offered)
    {
        const std::string repository = "skipbit/toolchains/" + std::string{ family };
        const scrap::TestSupport::FakeOciRegistry registry(_server, repository, offered.ingot, sha256Of, { .token = std::string{ RegistryToken }, .service = "e2e", .storagePath = "/storage/" + offered.version, .blob = {} });
        const std::string& digest = registry.manifestDigest();
        _manifestDigests[offered.version] = digest;
        return "registry = '127.0.0.1:" + std::to_string(_server.port()) + "/skipbit/toolchains'\ntag = '" + std::string{ family } + ":" + offered.version + "'\ndigest = '" + digest + "'\n";
    }

    std::map<std::string, std::string> _manifestDigests;

    scrap::TestSupport::HttpTestServer _server;
};

std::string lastLineOf(const std::string& text)
{
    const std::size_t end = text.find_last_not_of('\n');
    return text.substr(text.rfind('\n', end) + 1, end - text.rfind('\n', end));
}

}  // anonymous namespace

/**
 * Text that is no specifier is refused before anything is fetched or kept.
 */
TEST_F(CliE2ETest, InstallRefusesTextThatIsNotASpecifier)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });

    for (const char* text : { "", "@15.2.0", "gcc@", "gcc@15@2", "gcc@15.x" }) {
        auto result = runScrap({ "toolchain", "install", text }, { server.indexVariable() }, _root);

        ASSERT_TRUE(result.exitedNormally) << text;
        EXPECT_EQ(result.exitCode, 1) << text;
        EXPECT_NE(result.stderrText.find("is not a toolchain specifier"), std::string::npos) << result.stderrText;
        EXPECT_NE(result.stderrText.find("hint: write it as <family>[@<version>], such as 'gcc@15'\n"), std::string::npos) << result.stderrText;
    }
    EXPECT_EQ(server.requests(), 0U);
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains"));
}

/**
 * The word system names no toolchain to install.
 */
TEST_F(CliE2ETest, InstallRefusesTheWordSystem)
{
    const ToolchainServer server("gcc", {});

    auto result = runScrap({ "toolchain", "install", "system" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: 'system' is not a toolchain specifier: it names the compiler found on the system\n"
              "hint: write it as <family>[@<version>], such as 'gcc@15'\n");
    EXPECT_EQ(server.requests(), 0U);
}

/**
 * The index is fetched and saved, the ingot checked against it, and the
 * toolchain kept below SCRAP_HOME.
 */
TEST_F(CliE2ETest, InstallsAToolchainFromTheIndex)
{
    makeDummy("c++", "exit 0");
    const std::string compilerBefore = readFile("bin/c++");
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot("the installed compiler") } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    const std::string directory = "toolchains/gcc/15.2.0/" + hostDirectoryName();
    EXPECT_EQ(readFile(directory + "/bin/g++"), "the installed compiler");
    EXPECT_NE(result.stderrText.find("Installed 'gcc@15.2.0' at '" + (_root / directory).string() + "'\n"), std::string::npos) << result.stderrText;
    EXPECT_FALSE(readFile("index/toolchain.toml").empty());
    EXPECT_EQ(readFile("bin/c++"), compilerBefore);
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
}

/**
 * A toolchain kept in a registry is installed through the registry's token,
 * which the storage its layer moved to never sees, and is recorded by the
 * digest the index gives.
 */
TEST_F(CliE2ETest, InstallsAToolchainKeptInARegistry)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot("the installed compiler"), .inRegistry = true } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string directory = "toolchains/gcc/15.2.0/" + hostDirectoryName();
    EXPECT_EQ(readFile(directory + "/bin/g++"), "the installed compiler");
    EXPECT_NE(readFile(directory + "/.scrap-toolchain.toml").find(server.manifestDigest("15.2.0")), std::string::npos) << readFile(directory + "/.scrap-toolchain.toml");
    EXPECT_TRUE(server.storageServedWithoutTheToken());
    EXPECT_TRUE(std::filesystem::is_empty(_root / "toolchains" / ".work"));
}

/**
 * A toolchain kept in a registry is told apart from a build of it made again,
 * and replaced by it when forced.
 */
TEST_F(CliE2ETest, InstallTellsOfABuildMadeAgainInARegistryAndReplacesItWhenForced)
{
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot("first build"), .inRegistry = true } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    server.offer("gcc", { { .version = "15.2.0", .ingot = compilerIngot("second build"), .inRegistry = true } });

    auto told = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);
    auto forced = runScrap({ "toolchain", "install", "--force", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(told.exitCode, 0) << told.stderrText;
    EXPECT_NE(told.stderrText.find("warning: the index now lists a different build of 'gcc@15.2.0'\n"), std::string::npos) << told.stderrText;
    EXPECT_EQ(forced.exitCode, 0) << forced.stderrText;
    EXPECT_EQ(readFile("toolchains/gcc/15.2.0/" + hostDirectoryName() + "/bin/g++"), "second build");
}

/**
 * A shortened specifier takes the newest version it names that is offered.
 */
TEST_F(CliE2ETest, InstallsTheNewestVersionAShortenedSpecifierNames)
{
    const std::string ingot = compilerIngot();
    const std::vector<ToolchainOffer> offers{
        { .version = "15.1.0", .ingot = ingot },
        { .version = "15.2.0", .ingot = ingot },
        { .version = "15.3.0", .status = "disabled", .ingot = ingot },
        { .version = "150.1.0", .ingot = ingot },
    };
    const ToolchainServer server("gcc", offers);

    const std::vector<std::pair<std::string, std::string>> cases{ { "gcc@15", "15.2.0" }, { "gcc@15.1", "15.1.0" }, { "gcc", "150.1.0" } };
    for (const auto& [specifier, version] : cases) {
        auto result = runScrap({ "toolchain", "install", specifier }, { server.indexVariable() }, _root);

        EXPECT_EQ(result.exitCode, 0) << result.stderrText;
        EXPECT_NE(result.stderrText.find("Installed 'gcc@" + version + "' at"), std::string::npos) << result.stderrText;
        EXPECT_TRUE(std::filesystem::exists(_root / "toolchains/gcc" / version / hostDirectoryName() / "bin/g++")) << specifier;
    }
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains/gcc/15.3.0"));
}

/**
 * When nothing matches, the report lists what the index has.
 */
TEST_F(CliE2ETest, InstallListsTheVersionsInTheIndexWhenNoneMatches)
{
    const ToolchainServer server("gcc", { { .version = "15.1.0", .ingot = compilerIngot() }, { .version = "15.2.0", .ingot = compilerIngot() } });

    auto result = runScrap({ "toolchain", "install", "gcc@99" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText, "error: no toolchain matches 'gcc@99'\nhint: available versions include 15.2.0, 15.1.0\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains"));
}

/**
 * A download unlike what the index promised is not installed.
 */
TEST_F(CliE2ETest, InstallRefusesADownloadThatDoesNotMatchTheIndex)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot(), .declaredSha256 = sha256Of("something else") } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: the download of 'gcc@15.2.0' does not match the index\n"
                                     "hint: run the command again; if it keeps failing, report it\n"),
              std::string::npos)
        << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains/gcc"));
    EXPECT_TRUE(std::filesystem::is_empty(_root / "toolchains/.work"));
    EXPECT_FALSE(std::filesystem::exists(_root / "config.toml"));
}

/**
 * A failure part way through extracting does not look installed afterwards,
 * though members were written before it.
 */
TEST_F(CliE2ETest, InstallLeavesNothingThatLooksInstalledWhenExtractingFails)
{
    const std::string whole = compilerIngot().substr(0, 100);
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = whole } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: cannot install 'gcc@15.2.0': "), std::string::npos) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains/gcc"));
    EXPECT_TRUE(std::filesystem::is_empty(_root / "toolchains/.work"));
    EXPECT_FALSE(std::filesystem::exists(_root / "config.toml"));

    auto selecting = runScrap({ "toolchain", "select", "gcc@15.2.0" }, {}, _root);
    EXPECT_EQ(selecting.exitCode, 1);
    EXPECT_NE(selecting.stderrText.find("is not installed"), std::string::npos) << selecting.stderrText;
}

/**
 * What is installed stays until --force replaces it.
 */
TEST_F(CliE2ETest, InstallLeavesAnInstalledToolchainAloneUnlessForced)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    const std::string compiler = "toolchains/gcc/15.2.0/" + hostDirectoryName() + "/bin/g++";
    _temp->writeFile(compiler, "changed since");

    auto again = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(again.stderrText, "'gcc@15.2.0' is already installed at '" + (_root / "toolchains/gcc/15.2.0" / hostDirectoryName()).string() + "'\n");
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
    EXPECT_EQ(readFile(compiler), "changed since");

    auto forced = runScrap({ "toolchain", "install", "--force", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(forced.exitCode, 0) << forced.stderrText;
    EXPECT_EQ(server.timesFetched("15.2.0"), 2U);
    EXPECT_EQ(readFile(compiler), "compiler");
}

/**
 * A build of the same version made again is told of, not fetched.
 */
TEST_F(CliE2ETest, InstallTellsOfABuildMadeAgainWithoutFetchingIt)
{
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot("first build") } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    server.offer("gcc", { { .version = "15.2.0", .ingot = compilerIngot("second build") } });

    auto again = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(again.stderrText,
              "'gcc@15.2.0' is already installed at '" + (_root / "toolchains/gcc/15.2.0" / hostDirectoryName()).string()
                  + "'\n"
                    "warning: the index now lists a different build of 'gcc@15.2.0'\n"
                    "hint: run 'scrap toolchain install --force gcc@15.2.0' to replace it\n");
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
}

/**
 * An install whose record has no value to compare says only that it is
 * installed.
 */
TEST_F(CliE2ETest, InstallComparesNothingWhenTheRecordHoldsNoValue)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    installToolchain("gcc", "15.2.0");

    auto again = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("warning:"), std::string::npos) << again.stderrText;
    EXPECT_NE(again.stderrText.find("is already installed at"), std::string::npos) << again.stderrText;
    EXPECT_EQ(server.timesFetched("15.2.0"), 0U);
}

/**
 * An install whose record cannot be read is reported, and --force mends it.
 */
TEST_F(CliE2ETest, InstallReportsARecordItCannotReadAndForceReplacesIt)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    installToolchain("gcc", "15.2.0");
    const std::string record = "toolchains/gcc/15.2.0/" + hostDirectoryName() + "/.scrap-toolchain.toml";
    _temp->writeFile(record, "not a record");

    auto again = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(again.exitCode, 1);
    EXPECT_NE(again.stderrText.find("error: cannot use the installed toolchain: "), std::string::npos) << again.stderrText;
    EXPECT_NE(again.stderrText.find("hint: run 'scrap toolchain install --force gcc@15.2.0'\n"), std::string::npos) << again.stderrText;

    auto forced = runScrap({ "toolchain", "install", "--force", "gcc@15.2.0" }, { server.indexVariable() }, _root);
    EXPECT_EQ(forced.exitCode, 0) << forced.stderrText;
}

/**
 * What build cannot use is not installed, whatever its record says, and install
 * says so as build does.
 */
TEST_F(CliE2ETest, InstallReportsAToolchainWhoseCompilerIsGoneAndForceReplacesIt)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    installToolchain("gcc", "15.2.0");
    const std::filesystem::path compiler = _temp->path() / "toolchains/gcc/15.2.0" / hostDirectoryName() / "bin/g++";
    ASSERT_TRUE(std::filesystem::remove(compiler));

    auto again = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(again.exitCode, 1);
    EXPECT_NE(again.stderrText.find("error: cannot use the installed toolchain: "), std::string::npos) << again.stderrText;
    EXPECT_NE(again.stderrText.find("hint: run 'scrap toolchain install --force gcc@15.2.0'\n"), std::string::npos) << again.stderrText;
    EXPECT_FALSE(std::filesystem::exists(compiler));

    auto forced = runScrap({ "toolchain", "install", "--force", "gcc@15.2.0" }, { server.indexVariable() }, _root);
    EXPECT_EQ(forced.exitCode, 0) << forced.stderrText;
    EXPECT_TRUE(std::filesystem::exists(compiler));
}

/**
 * What the index says of a version does not undo that it is installed.
 */
TEST_F(CliE2ETest, InstallSaysWhatIsInstalledWhateverTheIndexSaysOfIt)
{
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    installToolchain("gcc", "15.2.0");
    const std::string installed = "'gcc@15.2.0' is already installed at '";

    const ToolchainServer disabled("gcc", { { .version = "15.2.0", .status = "disabled", .ingot = compilerIngot() } });
    auto stopped = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { disabled.indexVariable() }, _root);
    EXPECT_EQ(stopped.exitCode, 0) << stopped.stderrText;
    EXPECT_NE(stopped.stderrText.find(installed), std::string::npos) << stopped.stderrText;
    EXPECT_EQ(stopped.stderrText.find("error:"), std::string::npos) << stopped.stderrText;
    EXPECT_NE(stopped.stderrText.find("'\nwarning: 'gcc@15.2.0' is no longer provided\n"), std::string::npos) << stopped.stderrText;

    const ToolchainServer dropped("gcc", { { .version = "16.1.0", .ingot = compilerIngot() } });
    auto gone = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { dropped.indexVariable() }, _root);
    EXPECT_EQ(gone.exitCode, 0) << gone.stderrText;
    EXPECT_NE(gone.stderrText.find(installed), std::string::npos) << gone.stderrText;

    std::filesystem::remove_all(_root / "index");
    server.failIndex();
    auto offline = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);
    EXPECT_EQ(offline.exitCode, 0) << offline.stderrText;
    EXPECT_NE(offline.stderrText.find(installed), std::string::npos) << offline.stderrText;
}

/**
 * A deprecated version is installed, with a warning naming a newer one to
 * install, said again when it is asked for once more.
 */
TEST_F(CliE2ETest, InstallWarnsOfADeprecatedToolchain)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .status = "deprecated", .ingot = compilerIngot() }, { .version = "16.2.0", .ingot = compilerIngot() } });
    const std::string warning = "warning: 'gcc@15.2.0' is deprecated\n"
                                "hint: install a newer version, such as 'gcc@16.2.0'\n";

    auto installed = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);
    auto again = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(installed.exitCode, 0) << installed.stderrText;
    const std::string directory = (_root / "toolchains/gcc/15.2.0" / hostDirectoryName()).string();
    EXPECT_NE(installed.stderrText.find("Installed 'gcc@15.2.0' at '" + directory + "'\n" + warning
                                        + "Selected 'gcc@15.2.0' as the global default, since no toolchain was selected\n"),
              std::string::npos)
        << installed.stderrText;
    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_TRUE(again.stderrText.ends_with("'gcc@15.2.0' is already installed at '" + directory + "'\n" + warning)) << again.stderrText;
}

/**
 * An active version is installed without a word of its status.
 */
TEST_F(CliE2ETest, InstallWarnsOfNothingForAnActiveToolchain)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("warning:"), std::string::npos) << result.stderrText;
}

/**
 * Selecting a toolchain the saved copy of the index deprecates warns of it,
 * and the default is still kept.
 */
TEST_F(CliE2ETest, SelectWarnsOfADeprecatedToolchain)
{
    installToolchain("gcc", "15.2.0");
    const ToolchainServer server("gcc", { { .version = "15.2.0", .status = "deprecated", .ingot = compilerIngot() }, { .version = "16.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);

    auto result = runScrap({ "toolchain", "select", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText,
              "Selected 'gcc@15.2.0' as the global default\n"
              "warning: 'gcc@15.2.0' is deprecated\n"
              "hint: install a newer version, such as 'gcc@16.2.0'\n");
    EXPECT_NE(readFile("config.toml").find("toolchain = 'gcc@15.2.0'"), std::string::npos) << readFile("config.toml");
}

/**
 * Replacing is what the index has to allow, and a shortened specifier means what
 * the index offers.
 */
TEST_F(CliE2ETest, InstallAsksTheIndexWhenForcedOrWhenTheVersionIsShortened)
{
    installToolchain("gcc", "15.2.0");
    const ToolchainServer disabled("gcc", { { .version = "15.2.0", .status = "disabled", .ingot = compilerIngot() } });

    auto forced = runScrap({ "toolchain", "install", "--force", "gcc@15.2.0" }, { disabled.indexVariable() }, _root);
    EXPECT_EQ(forced.exitCode, 1);
    EXPECT_NE(forced.stderrText.find("is no longer provided"), std::string::npos) << forced.stderrText;
    EXPECT_TRUE(std::filesystem::exists(_root / "toolchains/gcc/15.2.0"));

    auto shortened = runScrap({ "toolchain", "install", "gcc@15" }, { disabled.indexVariable() }, _root);
    EXPECT_EQ(shortened.exitCode, 1);
    EXPECT_NE(shortened.stderrText.find("is no longer provided"), std::string::npos) << shortened.stderrText;
}

/**
 * Being installed still makes it the default, whatever the index says of it.
 */
TEST_F(CliE2ETest, InstallSelectsWhatIsInstalledWhenTheIndexNoLongerOffersIt)
{
    installToolchain("gcc", "15.2.0");
    const ToolchainServer disabled("gcc", { { .version = "15.2.0", .status = "disabled", .ingot = compilerIngot() } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { disabled.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Selected 'gcc@15.2.0' as the global default"), std::string::npos) << result.stderrText;
}

/**
 * What is installed and cannot be used is warned of, ahead of why the index
 * offers nothing to install in its place.
 */
TEST_F(CliE2ETest, InstallReportsWhatCannotBeUsedWhenTheIndexNoLongerOffersIt)
{
    installToolchain("gcc", "15.2.0");
    _temp->writeFile("toolchains/gcc/15.2.0/" + hostDirectoryName() + "/.scrap-toolchain.toml", "not a record");
    const ToolchainServer disabled("gcc", { { .version = "15.2.0", .status = "disabled", .ingot = compilerIngot() } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { disabled.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stderrText.starts_with("warning: cannot use the installed toolchain: ")) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nerror: 'gcc@15.2.0' is no longer provided\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("--force"), std::string::npos) << result.stderrText;
}

/**
 * The same holds when the index cannot be had: its failure follows the
 * warning.
 */
TEST_F(CliE2ETest, InstallReportsWhatCannotBeUsedWhenNoIndexCanBeHad)
{
    installToolchain("gcc", "15.2.0");
    _temp->writeFile("toolchains/gcc/15.2.0/" + hostDirectoryName() + "/.scrap-toolchain.toml", "not a record");
    ToolchainServer server("gcc", {});
    server.failIndex();

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stderrText.starts_with("warning: cannot use the installed toolchain: ")) << result.stderrText;
    EXPECT_NE(result.stderrText.find("\nerror: cannot fetch the toolchain index: "), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("--force"), std::string::npos) << result.stderrText;
}

/**
 * A version no longer offered is not installed, and the report names one that
 * is.
 */
TEST_F(CliE2ETest, InstallRefusesAToolchainNoLongerProvided)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() }, { .version = "15.3.0", .status = "disabled", .ingot = compilerIngot() } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.3.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText, "error: 'gcc@15.3.0' is no longer provided\nhint: install another version, such as 'gcc@15.2.0'\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains"));
}

/**
 * A version without an ingot for the host is not installed, and the report
 * names the host.
 */
TEST_F(CliE2ETest, InstallRefusesAToolchainWithoutABuildForTheHost)
{
    const ToolchainServer server("gcc", { { .version = "15.1.0", .ingot = compilerIngot() }, { .version = "15.2.0", .hasIngot = false } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText, "error: 'gcc@15.2.0' has no build for " + hostDirectoryName() + "\nhint: available versions for this host include 15.1.0\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains"));
}

/**
 * A toolchain that needs a newer scrap is not installed.
 */
TEST_F(CliE2ETest, InstallRefusesAToolchainThatNeedsANewerScrap)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot(), .extraToolchainKeys = "min_scrap_version = '999.0.0'\n" } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText, "error: 'gcc@15.2.0' needs scrap 999.0.0 or later\nhint: update scrap and run the command again\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains"));
}

/**
 * A toolchain that needs exactly the running scrap is installed, which shows
 * the version of the running scrap was read. The version comes from the
 * banner, since a build without release tags is 0.0.0.
 */
TEST_F(CliE2ETest, InstallTakesAToolchainThisScrapIsNewEnoughFor)
{
    const auto version = runScrap({ "--version" }, {}, _root);
    ASSERT_TRUE(version.exitedNormally);
    ASSERT_EQ(version.exitCode, 0) << version.stderrText;
    const std::optional<std::string> running = releaseInBanner(trim(version.stdoutText));
    ASSERT_TRUE(running.has_value()) << "banner: " << version.stdoutText;
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot(), .extraToolchainKeys = "min_scrap_version = '" + *running + "'\n" } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
}

#if defined(__linux__)
/**
 * An ingot that needs a newer glibc than the host has is not installed.
 */
TEST_F(CliE2ETest, InstallRefusesAToolchainThatNeedsANewerGlibc)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot(), .extraIngotKeys = "glibc_version = '999.0'\n" } });

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    const std::string prefix = "error: 'gcc@15.2.0' needs glibc 999.0 or later; this host has ";
    EXPECT_EQ(result.stderrText.substr(0, prefix.size()), prefix) << result.stderrText;
    EXPECT_NE(result.stderrText.find("hint: install an older version, or use a newer host\n"), std::string::npos) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains"));
}
#endif

/**
 * An index that cannot be fetched gives way to the saved copy, with a warning,
 * and without one the install fails.
 */
TEST_F(CliE2ETest, InstallFallsBackOnTheSavedIndex)
{
    ToolchainServer server("gcc", { { .version = "15.1.0", .ingot = compilerIngot() }, { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.1.0" }, { server.indexVariable() }, _root).exitCode, 0);
    server.failIndex();

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    const std::regex warning{ "^warning: [^\n]*status 500[^\n]*\nwarning: cannot fetch the toolchain index; using the copy fetched at [0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z\n" };
    EXPECT_TRUE(std::regex_search(result.stderrText, warning)) << result.stderrText;
    EXPECT_TRUE(std::filesystem::exists(_root / "toolchains/gcc/15.2.0"));
}

/**
 * One index does not answer for another: it would bring its own URLs and digests.
 */
TEST_F(CliE2ETest, InstallDoesNotFallBackOnTheCopyOfAnotherIndex)
{
    const ToolchainServer first("gcc", { { .version = "15.1.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.1.0" }, { first.indexVariable() }, _root).exitCode, 0);
    ToolchainServer other("gcc", {});
    other.failIndex();

    auto result = runScrap({ "toolchain", "install", "gcc@16" }, { other.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: cannot fetch the toolchain index: "), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("using the copy"), std::string::npos) << result.stderrText;
}

TEST_F(CliE2ETest, InstallFailsWhenNoIndexCanBeHad)
{
    ToolchainServer server("gcc", {});
    server.failIndex();

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: cannot fetch the toolchain index: "), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("hint: check the network connection and run the command again\n"), std::string::npos) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains"));
}

/**
 * The first toolchain installed becomes the default and stays it, while
 * versions of a family are kept side by side.
 */
TEST_F(CliE2ETest, InstallMakesTheFirstTheDefaultAndKeepsVersionsSideBySide)
{
    const ToolchainServer server("gcc", { { .version = "15.1.0", .ingot = compilerIngot() }, { .version = "15.2.0", .ingot = compilerIngot() } });

    auto first = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(first.exitCode, 0) << first.stderrText;
    EXPECT_EQ(lastLineOf(first.stderrText), "Selected 'gcc@15.2.0' as the global default, since no toolchain was selected");
    EXPECT_NE(readFile("config.toml").find("toolchain = 'gcc@15.2.0'"), std::string::npos) << readFile("config.toml");

    auto second = runScrap({ "toolchain", "install", "gcc@15.1.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(second.exitCode, 0) << second.stderrText;
    EXPECT_EQ(second.stderrText.find("Selected"), std::string::npos) << second.stderrText;
    EXPECT_NE(readFile("config.toml").find("toolchain = 'gcc@15.2.0'"), std::string::npos) << readFile("config.toml");
    EXPECT_TRUE(std::filesystem::exists(_root / "toolchains/gcc/15.1.0" / hostDirectoryName() / "bin/g++"));
    EXPECT_TRUE(std::filesystem::exists(_root / "toolchains/gcc/15.2.0" / hostDirectoryName() / "bin/g++"));
}

/**
 * A toolchain already installed becomes the default when none is set, without
 * being fetched.
 */
TEST_F(CliE2ETest, InstallSelectsAToolchainAlreadyInstalledWhenNoDefaultIsSet)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    ASSERT_EQ(runScrap({ "toolchain", "unselect" }, {}, _root).exitCode, 0);

    auto again = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(lastLineOf(again.stderrText), "Selected 'gcc@15.2.0' as the global default, since no toolchain was selected");
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
}

/**
 * A config.toml that cannot be read stops the install before anything is
 * fetched, and is left as it is.
 */
TEST_F(CliE2ETest, InstallStopsAtAConfigItCannotRead)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    _temp->writeFile("config.toml", "not = toml =");

    auto result = runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("hint: fix the file, or remove it to clear the settings it holds\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(server.requests(), 0U);
    EXPECT_EQ(readFile("config.toml"), "not = toml =");
}

/**
 * What install keeps is what a build then uses.
 */
TEST_F(CliE2ETest, BuildsWithAToolchainItInstalled)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot(compiler) } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    ASSERT_EQ(runScrap({ "new", "hello" }, {}, _root).exitCode, 0);

    auto built = runScrap({ "build" }, { realCompiler() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_NE(built.stderrText.find("Using the toolchain 'gcc@15.2.0'"), std::string::npos) << built.stderrText;
}

namespace {

/** A manifest of an executable that names @p toolchain. */
std::string manifestNaming(const std::string_view toolchain)
{
    return std::string{ ValidManifest } + "[toolchain]\nname = \"" + std::string{ toolchain } + "\"\n";
}

/** The text of a scrap.lock that fixes @p name alone, at @p digest for this host. */
std::string lockOf(const std::string_view name, const std::string_view digest)
{
    return "version = 1\n\n[toolchain]\nname = '" + std::string{ name } + "'\n\n[toolchain.digest]\n" + hostDirectoryName() + " = '" + std::string{ digest } + "'\n";
}

}  // anonymous namespace

/**
 * A build fixes the newest installed version the project names, and keeps to
 * it when a newer one is installed, until the project names another.
 */
TEST_F(CliE2ETest, BuildKeepsToTheToolchainItFixed)
{
    installWorkingToolchain("gcc", "15.1.0");
    installWorkingToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    const std::filesystem::path hello = _root / "hello";

    auto first = runScrap({ "build" }, {}, hello, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;
    EXPECT_NE(first.stderrText.find("Using the toolchain 'gcc@15.2.0' (from scrap.toml)\n"), std::string::npos) << first.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2.0", DigestOfInstalled));

    installWorkingToolchain("gcc", "15.3.0");
    for (const char* command : { "build", "run", "check" }) {
        auto kept = runScrap({ command, "--locked" }, {}, hello, BuildTimeout);
        EXPECT_NE(kept.stderrText.find("Using the toolchain 'gcc@15.2.0' (from scrap.toml, fixed by scrap.lock)\n"), std::string::npos) << command << kept.stderrText;
        EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2.0", DigestOfInstalled)) << command;
    }

    writeFile("hello/scrap.toml", manifestNaming("gcc@15.1"));
    auto locked = runScrap({ "build", "--locked" }, {}, hello, BuildTimeout);
    EXPECT_EQ(locked.exitCode, 1);
    EXPECT_EQ(locked.stderrText,
              "Using the toolchain 'gcc@15.1.0' (from scrap.toml)\n"
              "error: scrap.lock has to be updated, and --locked forbids it\n"
              "note: it does not hold the toolchain 'gcc@15.1.0', which the project names\n"
              "hint: run the command once without --locked to update scrap.lock\n");
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2.0", DigestOfInstalled));

    auto moved = runScrap({ "build" }, {}, hello, BuildTimeout);
    EXPECT_EQ(moved.exitCode, 0) << moved.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.1.0", DigestOfInstalled));
}

/**
 * The version scrap.lock fixes is used as it is, not as a series.
 */
TEST_F(CliE2ETest, BuildTakesTheFixedVersionAsItIsWritten)
{
    installWorkingToolchain("gcc", "15.2");
    installWorkingToolchain("gcc", "15.2.1");
    writeFile("hello/scrap.toml", manifestNaming("gcc"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", lockOf("gcc@15.2", DigestOfInstalled));

    auto built = runScrap({ "build" }, {}, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_NE(built.stderrText.find("Using the toolchain 'gcc@15.2' ("), std::string::npos) << built.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2", DigestOfInstalled));
}

/**
 * scrap.lock holds system by its name, and no toolchain for a project that
 * names none, whatever the global default is.
 */
TEST_F(CliE2ETest, BuildFixesOnlyTheToolchainTheProjectNames)
{
    installWorkingToolchain("gcc", "15.2.0");
    ASSERT_EQ(runScrap({ "toolchain", "select", "gcc@15.2.0" }, {}, _root).exitCode, 0);
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);
    const std::filesystem::path hello = _root / "hello";

    ASSERT_EQ(runScrap({ "build", "--locked" }, {}, hello, BuildTimeout).exitCode, 0);
    EXPECT_FALSE(std::filesystem::exists(hello / "scrap.lock"));

    writeFile("hello/scrap.toml", manifestNaming("system"));
    ASSERT_EQ(runScrap({ "build" }, { realCompiler() }, hello, BuildTimeout).exitCode, 0);
    EXPECT_EQ(readFile("hello/scrap.lock"), "version = 1\n\n[toolchain]\nname = 'system'\n");

    writeFile("hello/scrap.toml", ValidManifest);
    auto locked = runScrap({ "build", "--locked" }, {}, hello, BuildTimeout);
    EXPECT_EQ(locked.exitCode, 1);
    EXPECT_NE(locked.stderrText.find("note: it holds the toolchain 'system', and the project no longer names one\n"), std::string::npos) << locked.stderrText;
    ASSERT_EQ(runScrap({ "build" }, {}, hello, BuildTimeout).exitCode, 0);
    EXPECT_FALSE(std::filesystem::exists(hello / "scrap.lock"));
}

/**
 * SCRAP_TOOLCHAIN is used in place of the fixed toolchain, which stays in
 * scrap.lock, or stays out of it.
 */
TEST_F(CliE2ETest, BuildLeavesTheFixedToolchainWhenTheVariableNamesAnother)
{
    installWorkingToolchain("gcc", "15.1.0");
    installWorkingToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    const std::filesystem::path hello = _root / "hello";

    ASSERT_EQ(runScrap({ "build", "--locked" }, { "SCRAP_TOOLCHAIN=gcc@15.1.0" }, hello, BuildTimeout).exitCode, 0);
    EXPECT_FALSE(std::filesystem::exists(hello / "scrap.lock"));

    writeFile("hello/scrap.lock", lockOf("gcc@15.2.0", DigestOfInstalled));
    auto built = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=gcc@15.1.0" }, hello, BuildTimeout);
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_NE(built.stderrText.find("Using the toolchain 'gcc@15.1.0' (from SCRAP_TOOLCHAIN, overriding scrap.toml)\n"), std::string::npos) << built.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2.0", DigestOfInstalled));
}

/**
 * The digests for other hosts come from the saved copy of the index, and are
 * not read again. The one for this host is added where it is missing.
 */
TEST_F(CliE2ETest, BuildFixesTheDigestsTheSavedIndexHas)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    const std::string ingot = compilerIngot(compiler);
    const std::string digest = "sha256:" + sha256Of(ingot);
    const auto otherIngot = [](const char digit) {
        return "\n[[toolchains.ingots]]\nplatform = 'other'\narch = 'host'\nurl = 'https://example.org/i'\nsha256 = '" + std::string(64, digit) + "'\n";
    };
    const auto other = [](const char digit) {
        return "other-host = 'sha256:" + std::string(64, digit) + "'\n";
    };
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = ingot, .extraIngotKeys = otherIngot('a') } });
    const std::vector<std::string> index{ server.indexVariable() };
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, index, _root).exitCode, 0);
    writeFile("hello/scrap.toml", manifestNaming("gcc"));
    writeFile("hello/src/main.cpp", MainSource);
    const std::filesystem::path hello = _root / "hello";
    const std::size_t requests = server.requests();

    ASSERT_EQ(runScrap({ "build" }, index, hello, BuildTimeout).exitCode, 0);
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2.0", digest) + other('a'));
    EXPECT_EQ(server.requests(), requests);

    server.offer("gcc", { { .version = "15.2.0", .ingot = ingot, .extraIngotKeys = otherIngot('b') } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, index, _root).exitCode, 0);
    ASSERT_EQ(runScrap({ "build", "--locked" }, index, hello, BuildTimeout).exitCode, 0);

    const std::string withoutThisHost = "version = 1\n\n[toolchain]\nname = 'gcc@15.2.0'\n\n[toolchain.digest]\n" + other('a');
    writeFile("hello/scrap.lock", withoutThisHost);
    auto locked = runScrap({ "build", "--locked" }, index, hello, BuildTimeout);
    EXPECT_EQ(locked.exitCode, 1);
    EXPECT_NE(locked.stderrText.find("note: it holds no digest of the toolchain 'gcc@15.2.0' for this OS and architecture\n"), std::string::npos) << locked.stderrText;
    ASSERT_EQ(runScrap({ "build" }, index, hello, BuildTimeout).exitCode, 0);
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2.0", digest) + other('a'));
}

/**
 * An installed toolchain that is another build than the fixed one stops the
 * build, with what brings the two together.
 */
TEST_F(CliE2ETest, BuildStopsWhenAnotherBuildOfTheToolchainIsFixed)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot(compiler) } });
    const std::vector<std::string> index{ server.indexVariable() };
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, index, _root).exitCode, 0);
    const std::string made = compilerIngot(compiler + "# again\n");
    const std::string fixed = lockOf("gcc@15.2.0", "sha256:" + sha256Of(made));
    const std::string difference = "error: the installed toolchain 'gcc@15.2.0' is not the build scrap.lock fixes\n"
                                   "note: scrap.lock fixes sha256:"
                                   + sha256Of(made) + "\nnote: sha256:" + sha256Of(compilerIngot(compiler)) + " is installed\n";
    writeFile("hello/scrap.toml", manifestNaming("gcc"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", fixed);
    const std::filesystem::path hello = _root / "hello";

    auto unlisted = runScrap({ "build" }, index, hello, BuildTimeout);
    EXPECT_EQ(unlisted.exitCode, 1);
    EXPECT_EQ(unlisted.stderrText,
              difference + "hint: run 'scrap update --toolchain' to move scrap.lock to the newest installed version scrap.toml names, or 'scrap toolchain update' first if scrap.lock is newer than the saved index\n");

    server.offer("gcc", { { .version = "15.2.0", .ingot = made } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, index, _root).exitCode, 0);
    auto listed = runScrap({ "build" }, index, hello, BuildTimeout);
    EXPECT_EQ(listed.exitCode, 1);
    EXPECT_EQ(listed.stderrText, difference + "hint: run 'scrap toolchain install --force gcc@15.2.0' to install the one scrap.lock fixes\n");
    EXPECT_FALSE(std::filesystem::exists(hello / "build"));

    ASSERT_EQ(runScrap({ "toolchain", "install", "--force", "gcc@15.2.0" }, index, _root).exitCode, 0);
    auto built = runScrap({ "build", "--locked" }, index, hello, BuildTimeout);
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), fixed);
}

/**
 * A build installs the version scrap.lock fixes when it is not installed,
 * unless --offline forbids that, and leaves the global default as it is.
 */
TEST_F(CliE2ETest, BuildInstallsTheFixedToolchain)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    const std::string ingot = compilerIngot(compiler);
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = ingot }, { .version = "15.3.0", .ingot = ingot } });
    const std::vector<std::string> index{ server.indexVariable() };
    const std::string fixed = lockOf("gcc@15.2.0", "sha256:" + sha256Of(ingot));
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", fixed);
    const std::filesystem::path hello = _root / "hello";

    auto offline = runScrap({ "build", "--offline" }, index, hello, BuildTimeout);
    EXPECT_EQ(offline.exitCode, 1);
    EXPECT_EQ(offline.stderrText,
              "error: cannot install the toolchain 'gcc@15.2.0' that scrap.lock fixes, and --offline forbids using the network\n"
              "hint: run the command once without --offline to install it\n");
    EXPECT_EQ(server.requests(), 0U);

    auto built = runScrap({ "build", "--locked" }, index, hello, BuildTimeout);
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_NE(built.stderrText.find("Installed 'gcc@15.2.0' at '"), std::string::npos) << built.stderrText;
    EXPECT_NE(built.stderrText.find("Using the toolchain 'gcc@15.2.0' (from scrap.toml, fixed by scrap.lock)\n"), std::string::npos) << built.stderrText;
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
    EXPECT_EQ(server.timesFetched("15.3.0"), 0U);
    EXPECT_EQ(readFile("hello/scrap.lock"), fixed);
    EXPECT_FALSE(std::filesystem::exists(_root / "config.toml"));

    auto again = runScrap({ "build", "--offline" }, index, hello, BuildTimeout);
    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
}

/**
 * When the index does not list the version scrap.lock fixes, doing what the
 * hint says gets the build past it. Installing another version alone does not.
 */
TEST_F(CliE2ETest, TheHintMovesTheLockFromAVersionTheIndexDoesNotList)
{
    const std::string ingot = compilerIngot("#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n");
    const ToolchainServer server("gcc", { { .version = "15.3.0", .ingot = ingot } });
    const std::vector<std::string> index{ server.indexVariable() };
    const std::string fixed = lockOf("gcc@15.2.0", DigestOfInstalled);
    const std::string moved = lockOf("gcc@15.3.0", "sha256:" + sha256Of(ingot));
    const std::string error = "error: no toolchain matches 'gcc@15.2.0', which scrap.lock fixes\n";
    const std::string moveLock = "hint: run 'scrap toolchain install gcc@15', then 'scrap update --toolchain' to move scrap.lock to the newest installed version scrap.toml names\n";
    const std::string renameIt = "hint: name another version under [toolchain] in scrap.toml\n";
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", fixed);
    const std::filesystem::path hello = _root / "hello";

    EXPECT_EQ(runScrap({ "build" }, index, hello, BuildTimeout).stderrText, error + moveLock);
    EXPECT_EQ(runScrap({ "fetch" }, index, hello).stderrText, error + moveLock);

    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15" }, index, hello).exitCode, 0);
    EXPECT_EQ(runScrap({ "build" }, index, hello, BuildTimeout).stderrText, error + moveLock);
    ASSERT_EQ(runScrap({ "update", "--toolchain" }, index, hello).exitCode, 0);
    auto built = runScrap({ "build", "--locked" }, index, hello, BuildTimeout);
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), moved);

    writeFile("hello/scrap.lock", fixed);
    for (const std::string named : { "gcc@15.2", "gcc@15.2.0", "gcc@15.02.0" }) {
        writeFile("hello/scrap.toml", manifestNaming(named));
        EXPECT_EQ(runScrap({ "build" }, index, hello, BuildTimeout).stderrText, error + renameIt) << named;
    }
    writeFile("hello/scrap.toml", manifestNaming("gcc@15.3.0"));
    auto renamed = runScrap({ "build" }, index, hello, BuildTimeout);
    EXPECT_EQ(renamed.exitCode, 0) << renamed.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), moved);
}

/**
 * When what scrap.toml names needs a newer scrap, that is what the hint asks
 * for.
 */
TEST_F(CliE2ETest, TheHintAsksForANewerScrapWhenWhatTheProjectNamesNeedsOne)
{
    const ToolchainServer server("gcc", { { .version = "15.3.0", .ingot = compilerIngot(), .extraToolchainKeys = "min_scrap_version = '99.0.0'\n" } });
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", lockOf("gcc@15.2.0", DigestOfInstalled));

    auto built = runScrap({ "build" }, { server.indexVariable() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 1);
    EXPECT_EQ(built.stderrText, "error: no toolchain matches 'gcc@15.2.0', which scrap.lock fixes\nhint: update scrap and run the command again\n");
}

/**
 * An index that lists another build than the one scrap.lock fixes installs
 * nothing.
 */
TEST_F(CliE2ETest, BuildInstallsNoOtherBuildThanTheFixedOne)
{
    const std::string ingot = compilerIngot();
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = ingot } });
    const std::string other = "sha256:" + std::string(64, 'a');
    writeFile("hello/scrap.toml", manifestNaming("gcc"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", lockOf("gcc@15.2.0", other));

    auto built = runScrap({ "build" }, { server.indexVariable() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 1);
    EXPECT_EQ(built.stderrText,
              "error: the toolchain index lists another build of 'gcc@15.2.0' than the one scrap.lock fixes\n"
              "note: scrap.lock fixes "
                  + other + "\nnote: the index lists sha256:" + sha256Of(ingot) + "\n");
    EXPECT_EQ(server.timesFetched("15.2.0"), 0U);
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2.0", other));
}

/**
 * The version scrap.lock fixes is installed as it is written, and a lock with
 * no digest for this host gains the one the index lists, unless --locked.
 */
TEST_F(CliE2ETest, BuildInstallsTheFixedVersionAsItIsWritten)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    const std::string ingot = compilerIngot(compiler);
    const ToolchainServer server("gcc", { { .version = "15.2", .ingot = ingot }, { .version = "15.2.1", .ingot = ingot } });
    const std::vector<std::string> index{ server.indexVariable() };
    const std::string otherHost = "other-host = 'sha256:" + std::string(64, 'a') + "'\n";
    const std::string withoutThisHost = "version = 1\n\n[toolchain]\nname = 'gcc@15.2'\n\n[toolchain.digest]\n" + otherHost;
    writeFile("hello/scrap.toml", manifestNaming("gcc"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", withoutThisHost);
    const std::filesystem::path hello = _root / "hello";

    auto locked = runScrap({ "build", "--locked" }, index, hello, BuildTimeout);
    EXPECT_EQ(locked.exitCode, 1);
    EXPECT_EQ(locked.stderrText,
              "error: scrap.lock has to be updated, and --locked forbids it\n"
              "note: it holds no digest of the toolchain 'gcc@15.2' for this OS and architecture\n"
              "hint: run the command once without --locked to update scrap.lock\n");
    EXPECT_EQ(server.timesFetched("15.2"), 0U);

    auto built = runScrap({ "build" }, index, hello, BuildTimeout);
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_EQ(server.timesFetched("15.2"), 1U);
    EXPECT_EQ(server.timesFetched("15.2.1"), 0U);
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2", "sha256:" + sha256Of(ingot)) + otherHost);
}

/**
 * A toolchain another run installs while this one fetches it stays in place,
 * so the compiler that run uses is there throughout; --force replaces it.
 */
TEST_F(CliE2ETest, InstallKeepsAToolchainInstalledMeanwhile)
{
    const std::string ingot = compilerIngot();
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = ingot, .whenFetched = [this, &ingot] {
        installWorkingToolchain("gcc", "15.2.0");
        recordDigest("gcc", "15.2.0", "sha256:" + sha256Of(ingot));
    } } });
    const std::vector<std::string> index{ server.indexVariable() };
    const std::string compiler = "toolchains/gcc/15.2.0/" + hostDirectoryName() + "/bin/g++";
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", lockOf("gcc@15.2.0", "sha256:" + sha256Of(ingot)));

    auto built = runScrap({ "build" }, index, _root / "hello", BuildTimeout);
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_NE(readFile(compiler), "compiler");

    std::filesystem::remove_all(_root / "toolchains");
    auto installed = runScrap({ "toolchain", "install", "gcc@15.2.0" }, index, _root);
    EXPECT_EQ(installed.exitCode, 0) << installed.stderrText;
    EXPECT_NE(readFile(compiler), "compiler");

    std::filesystem::remove_all(_root / "toolchains");
    auto forced = runScrap({ "toolchain", "install", "--force", "gcc@15.2.0" }, index, _root);
    EXPECT_EQ(forced.exitCode, 0) << forced.stderrText;
    EXPECT_EQ(readFile(compiler), "compiler");
    EXPECT_EQ(server.timesFetched("15.2.0"), 3U);
}

/**
 * The toolchain SCRAP_TOOLCHAIN names is used, and the fixed one is not
 * installed for it.
 */
TEST_F(CliE2ETest, BuildInstallsNothingForTheToolchainTheVariableNames)
{
    installWorkingToolchain("gcc", "15.1.0");
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", lockOf("gcc@15.2.0", DigestOfInstalled));

    auto built = runScrap({ "build" }, { server.indexVariable(), "SCRAP_TOOLCHAIN=gcc@15.1.0" }, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_EQ(server.requests(), 0U);
}

/**
 * A fetch installs the version scrap.lock fixes ahead of a build, whatever
 * SCRAP_TOOLCHAIN says, and nothing when the project no longer names it.
 */
TEST_F(CliE2ETest, FetchInstallsTheFixedToolchain)
{
    const std::string ingot = compilerIngot();
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = ingot } });
    const std::vector<std::string> environment{ server.indexVariable(), "SCRAP_TOOLCHAIN=gcc@15.1.0" };
    const std::string fixed = lockOf("gcc@15.2.0", "sha256:" + sha256Of(ingot));
    writeFile("hello/scrap.toml", manifestNaming("gcc@16"));
    writeFile("hello/scrap.lock", fixed);
    const std::filesystem::path hello = _root / "hello";

    ASSERT_EQ(runScrap({ "fetch" }, environment, hello).exitCode, 0);
    EXPECT_EQ(server.requests(), 0U);

    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    auto fetched = runScrap({ "fetch", "--locked" }, environment, hello);
    EXPECT_EQ(fetched.exitCode, 0) << fetched.stderrText;
    EXPECT_NE(fetched.stderrText.find("Installed 'gcc@15.2.0' at '"), std::string::npos) << fetched.stderrText;
    EXPECT_EQ(fetched.stderrText.find("Nothing to fetch"), std::string::npos) << fetched.stderrText;
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
    EXPECT_EQ(readFile("hello/scrap.lock"), fixed);
    EXPECT_FALSE(std::filesystem::exists(_root / "config.toml"));

    ASSERT_EQ(runScrap({ "fetch" }, environment, hello).exitCode, 0);
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
}

/**
 * A fetch stops when the version scrap.lock fixes is installed and cannot be
 * used, as the build it is run for would.
 */
TEST_F(CliE2ETest, FetchStopsWhenTheFixedToolchainCannotBeUsed)
{
    const std::string ingot = compilerIngot();
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = ingot } });
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/scrap.lock", lockOf("gcc@15.2.0", "sha256:" + sha256Of(ingot)));
    const std::filesystem::path directory = _root / "toolchains/gcc/15.2.0" / hostDirectoryName();
    const std::string record = (directory / ".scrap-toolchain.toml").string();
    std::filesystem::create_directories(directory.parent_path());
    // A link to itself cannot be followed even by a user every permission lets in.
    std::filesystem::create_directory_symlink(directory.filename(), directory);

    auto unchecked = runScrap({ "fetch" }, { server.indexVariable() }, _root / "hello");
    EXPECT_EQ(unchecked.exitCode, 1);
    EXPECT_TRUE(unchecked.stderrText.starts_with("error: cannot use the installed toolchain: '" + record + "' cannot be checked: ")) << unchecked.stderrText;

    std::filesystem::remove(directory);
    installToolchain("gcc", "15.2.0");
    _temp->writeFile("toolchains/gcc/15.2.0/" + hostDirectoryName() + "/.scrap-toolchain.toml", "not a record");
    auto broken = runScrap({ "fetch" }, { server.indexVariable() }, _root / "hello");
    EXPECT_EQ(broken.exitCode, 1);
    EXPECT_TRUE(broken.stderrText.starts_with("error: cannot use the installed toolchain: '" + record + "'")) << broken.stderrText;
    EXPECT_TRUE(broken.stderrText.ends_with("hint: run 'scrap toolchain install --force gcc@15.2.0'\n")) << broken.stderrText;
    EXPECT_EQ(server.requests(), 0U);
}

/**
 * A fetch stops, whatever SCRAP_TOOLCHAIN says, when the installed toolchain
 * is not known to be the build scrap.lock fixes, with the error of the build
 * it is run for.
 */
TEST_F(CliE2ETest, FetchStopsWhenTheInstalledToolchainIsNotTheFixedBuild)
{
    installWorkingToolchain("gcc", "15.2.0");
    const std::string other = lockOf("gcc@15.2.0", "sha256:" + std::string(64, 'a'));
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", other);
    const std::filesystem::path hello = _root / "hello";

    auto built = runScrap({ "build", "--offline" }, {}, hello, BuildTimeout);
    auto fetched = runScrap({ "fetch" }, { "SCRAP_TOOLCHAIN=system" }, hello);
    EXPECT_EQ(fetched.exitCode, 1);
    EXPECT_TRUE(fetched.stderrText.starts_with("error: the installed toolchain 'gcc@15.2.0' is not the build scrap.lock fixes\n")) << fetched.stderrText;
    EXPECT_EQ(fetched.stderrText, built.stderrText);
    EXPECT_EQ(readFile("hello/scrap.lock"), other);

    installToolchain("gcc", "15.2.0");
    auto builtUnrecorded = runScrap({ "build", "--offline" }, {}, hello, BuildTimeout);
    auto unrecorded = runScrap({ "fetch" }, {}, hello);
    EXPECT_EQ(unrecorded.exitCode, 1);
    EXPECT_TRUE(unrecorded.stderrText.starts_with("error: the installed toolchain 'gcc@15.2.0' has no digest recorded for scrap.lock to fix\n")) << unrecorded.stderrText;
    EXPECT_EQ(unrecorded.stderrText, builtUnrecorded.stderrText);
}

/**
 * A fetch that installs the fixed toolchain adds the digest of this host that
 * scrap.lock lacks, so a locked build follows it.
 */
TEST_F(CliE2ETest, FetchAddsTheDigestOfThisHost)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    const std::string ingot = compilerIngot(compiler);
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = ingot } });
    const std::vector<std::string> index{ server.indexVariable() };
    const std::string otherHost = "other-host = 'sha256:" + std::string(64, 'a') + "'\n";
    const std::string withoutThisHost = "version = 1\n\n[toolchain]\nname = 'gcc@15.2.0'\n\n[toolchain.digest]\n" + otherHost;
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", withoutThisHost);
    const std::filesystem::path hello = _root / "hello";

    auto locked = runScrap({ "fetch", "--locked" }, index, hello);
    EXPECT_EQ(locked.exitCode, 1);
    EXPECT_EQ(server.timesFetched("15.2.0"), 0U);
    EXPECT_EQ(readFile("hello/scrap.lock"), withoutThisHost);

    auto fetched = runScrap({ "fetch" }, index, hello);
    EXPECT_EQ(fetched.exitCode, 0) << fetched.stderrText;
    EXPECT_EQ(server.timesFetched("15.2.0"), 1U);
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.2.0", "sha256:" + sha256Of(ingot)) + otherHost);

    auto built = runScrap({ "build", "--locked" }, index, hello, BuildTimeout);
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
}

/**
 * A fetch adds the digest of this host for a toolchain that is installed
 * already, whatever SCRAP_TOOLCHAIN says, and with --locked stops as the
 * build it is run for does.
 */
TEST_F(CliE2ETest, FetchAddsTheDigestOfAnInstalledToolchain)
{
    installWorkingToolchain("gcc", "15.2.0");
    const std::string otherHost = "other-host = 'sha256:" + std::string(64, 'a') + "'\n";
    const std::string withoutThisHost = "version = 1\n\n[toolchain]\nname = 'gcc@15.2.0'\n\n[toolchain.digest]\n" + otherHost;
    const std::string complete = lockOf("gcc@15.2.0", DigestOfInstalled) + otherHost;
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("hello/scrap.lock", withoutThisHost);
    const std::filesystem::path hello = _root / "hello";

    auto stopped = runScrap({ "build", "--offline", "--locked" }, {}, hello, BuildTimeout);
    auto locked = runScrap({ "fetch", "--locked" }, {}, hello);
    EXPECT_EQ(locked.exitCode, 1);
    EXPECT_TRUE(locked.stderrText.starts_with("error: scrap.lock has to be updated, and --locked forbids it\n")) << locked.stderrText;
    EXPECT_TRUE(stopped.stderrText.ends_with(locked.stderrText)) << stopped.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), withoutThisHost);

    auto fetched = runScrap({ "fetch" }, { "SCRAP_TOOLCHAIN=system" }, hello);
    EXPECT_EQ(fetched.exitCode, 0);
    EXPECT_EQ(fetched.stderrText, "Nothing to fetch: the project has no dependency from git or a URL\n");
    EXPECT_EQ(readFile("hello/scrap.lock"), complete);

    auto built = runScrap({ "build", "--offline", "--locked" }, {}, hello, BuildTimeout);
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    auto again = runScrap({ "fetch", "--locked" }, {}, hello);
    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(readFile("hello/scrap.lock"), complete);
}

/**
 * An update of the toolchain moves scrap.lock to the newest installed version
 * the project names, whatever SCRAP_TOOLCHAIN says, and nothing else there.
 */
TEST_F(CliE2ETest, UpdatesTheFixedToolchainAlone)
{
    installWorkingToolchain("gcc", "15.2.0");
    installWorkingToolchain("gcc", "15.3.0");
    installWorkingToolchain("gcc", "16.1.0");
    const std::string mylib = "\n[[dependency]]\nname = 'mylib'\npath = '../mylib'\n";
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/scrap.lock", lockOf("gcc@15.2.0", DigestOfInstalled) + mylib);
    const std::filesystem::path hello = _root / "hello";

    auto moved = runScrap({ "update", "--toolchain" }, { "SCRAP_TOOLCHAIN=gcc@16" }, hello);
    EXPECT_EQ(moved.exitCode, 0);
    EXPECT_EQ(moved.stderrText, "Updated the toolchain from 'gcc@15.2.0' to 'gcc@15.3.0'\n");
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.3.0", DigestOfInstalled) + mylib);

    auto again = runScrap({ "dependency", "update", "--toolchain" }, {}, hello);
    EXPECT_EQ(again.exitCode, 0);
    EXPECT_EQ(again.stderrText, "Nothing to update: scrap.lock is up to date\n");

    const std::string fromElsewhere = lockOf("gcc@15.3.0", DigestOfInstalled) + "other-host = '" + std::string{ DigestOfInstalled } + "'\n" + mylib;
    writeFile("hello/scrap.lock", fromElsewhere);
    ASSERT_EQ(runScrap({ "update", "--toolchain" }, {}, hello).exitCode, 0);
    EXPECT_EQ(readFile("hello/scrap.lock"), fromElsewhere);

    const std::string otherHost = "version = 1\n\n[toolchain]\nname = 'gcc@15.3.0'\n\n[toolchain.digest]\nother-host = '" + std::string{ DigestOfInstalled } + "'\n" + mylib;
    writeFile("hello/scrap.lock", otherHost);
    ASSERT_EQ(runScrap({ "update", "--toolchain" }, {}, hello).exitCode, 0);
    EXPECT_EQ(readFile("hello/scrap.lock"), fromElsewhere);

    recordDigest("gcc", "15.3.0", std::string(64, '2'));
    auto rebuilt = runScrap({ "update", "--toolchain" }, {}, hello);
    EXPECT_EQ(rebuilt.stderrText, "Updated the digests of the toolchain 'gcc@15.3.0'\n");
    EXPECT_EQ(readFile("hello/scrap.lock"), lockOf("gcc@15.3.0", "sha256:" + std::string(64, '2')) + mylib);

    writeFile("hello/scrap.toml", manifestNaming("system"));
    ASSERT_EQ(runScrap({ "update", "--toolchain" }, {}, hello).exitCode, 0);
    EXPECT_EQ(readFile("hello/scrap.lock"), "version = 1\n\n[toolchain]\nname = 'system'\n" + mylib);
}

/**
 * An update of the toolchain that has none to move to leaves scrap.lock as it
 * is.
 */
TEST_F(CliE2ETest, UpdateReportsAToolchainItCannotMoveTo)
{
    writeFile("hello/scrap.toml", ValidManifest);
    const std::filesystem::path hello = _root / "hello";

    auto unnamed = runScrap({ "update", "--toolchain" }, {}, hello);
    EXPECT_EQ(unnamed.exitCode, 1);
    EXPECT_EQ(unnamed.stderrText, "error: the project names no toolchain\nhint: name one under [toolchain] in scrap.toml, such as name = \"gcc@15\"\n");

    const std::string lock = lockOf("gcc@15.2.0", DigestOfInstalled);
    writeFile("hello/scrap.toml", manifestNaming("gcc@16"));
    writeFile("hello/scrap.lock", lock);
    auto missing = runScrap({ "update", "--toolchain" }, {}, hello);
    EXPECT_EQ(missing.exitCode, 1);
    EXPECT_EQ(missing.stderrText, "error: toolchain 'gcc@16' is not installed\nhint: run 'scrap toolchain install gcc@16'\n");

    auto both = runScrap({ "update", "--toolchain", "mylib" }, {}, hello);
    EXPECT_EQ(both.exitCode, 2);
    EXPECT_EQ(both.stderrText,
              "error: --toolchain updates the toolchain alone, and takes no dependency\n"
              "hint: run the command once with --toolchain, and once with the dependencies\n");
    EXPECT_EQ(readFile("hello/scrap.lock"), lock);
}

/**
 * The commands on toolchains tell the version scrap.lock fixes as the one used
 * here, and that it is gone once it is uninstalled.
 */
TEST_F(CliE2ETest, TellsTheFixedToolchainAsTheOneUsedHere)
{
    installWorkingToolchain("gcc", "15.2.0");
    installWorkingToolchain("gcc", "15.3.0");
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/scrap.lock", lockOf("gcc@15.2.0", DigestOfInstalled));
    const std::filesystem::path hello = _root / "hello";
    const std::string reason = "from scrap.toml, fixed by scrap.lock";
    const auto lineOf = [](const std::string& text, const std::string_view name) {
        const std::size_t at = text.find(name);
        return (at == std::string::npos) ? std::string{} : text.substr(at, text.find('\n', at) - at);
    };

    auto listed = runScrap({ "toolchain", "list" }, {}, hello);
    EXPECT_EQ(listed.exitCode, 0) << listed.stderrText;
    EXPECT_NE(lineOf(listed.stdoutText, "gcc@15.2.0").find(reason), std::string::npos) << listed.stdoutText;
    EXPECT_EQ(lineOf(listed.stdoutText, "gcc@15.3.0").find("from"), std::string::npos) << listed.stdoutText;

    auto told = runScrap({ "toolchain", "info", "gcc@15.2.0" }, {}, hello);
    EXPECT_NE(lineOf(told.stdoutText, "used here").find(reason), std::string::npos) << told.stdoutText;
    auto newer = runScrap({ "toolchain", "info", "gcc@15.3.0" }, {}, hello);
    EXPECT_EQ(lineOf(newer.stdoutText, "used here").find(reason), std::string::npos) << newer.stdoutText;

    auto gone = runScrap({ "toolchain", "uninstall", "gcc@15.2.0" }, {}, hello);
    EXPECT_EQ(gone.exitCode, 0);
    EXPECT_NE(gone.stderrText.find("warning: scrap.lock names 'gcc@15.2.0', which is no longer installed; builds here stop until it is installed again\n"
                                   "hint: run 'scrap toolchain install gcc@15.2.0'\n"),
              std::string::npos)
        << gone.stderrText;
}

/**
 * A scrap.lock that cannot be read is warned about, and the toolchains are
 * still listed; one SCRAP_TOOLCHAIN comes before is not read.
 */
TEST_F(CliE2ETest, ListsTheToolchainsWhenTheLockfileCannotBeRead)
{
    installWorkingToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", manifestNaming("gcc@15"));
    writeFile("hello/scrap.lock", "version = 'x'\n");
    const std::filesystem::path hello = _root / "hello";

    auto listed = runScrap({ "toolchain", "list" }, {}, hello);
    EXPECT_EQ(listed.exitCode, 0);
    EXPECT_NE(listed.stdoutText.find("gcc@15.2.0"), std::string::npos) << listed.stdoutText;
    EXPECT_NE(listed.stderrText.find("scrap.lock:1:11: warning: version: must be an integer\n"), std::string::npos) << listed.stderrText;

    auto passedOver = runScrap({ "toolchain", "list" }, { "SCRAP_TOOLCHAIN=gcc" }, hello);
    EXPECT_EQ(passedOver.stderrText.find("scrap.lock"), std::string::npos) << passedOver.stderrText;
}

/**
 * A toolchain installed without a record of its digest cannot be fixed.
 */
TEST_F(CliE2ETest, BuildFixesNoToolchainWithoutADigest)
{
    installToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", manifestNaming("gcc"));
    writeFile("hello/src/main.cpp", MainSource);

    auto built = runScrap({ "build" }, {}, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 1);
    EXPECT_EQ(built.stderrText,
              "error: the installed toolchain 'gcc@15.2.0' has no digest recorded for scrap.lock to fix\n"
              "hint: run 'scrap toolchain install --force gcc@15.2.0' to install it again\n");
    EXPECT_FALSE(std::filesystem::exists(_root / "hello" / "scrap.lock"));
}

/**
 * A build with a deprecated toolchain goes on, and warns of it with a newer
 * one to install.
 */
TEST_F(CliE2ETest, BuildWarnsOfADeprecatedToolchain)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    const ToolchainServer server("gcc",
                                 { { .version = "15.2.0", .status = "deprecated", .ingot = compilerIngot(compiler) }, { .version = "16.2.0", .ingot = compilerIngot(compiler) } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    ASSERT_EQ(runScrap({ "new", "hello" }, {}, _root).exitCode, 0);

    auto built = runScrap({ "build" }, { realCompiler(), server.indexVariable() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_NE(built.stderrText.find("Using the toolchain 'gcc@15.2.0' (from the global default)\n"
                                    "warning: 'gcc@15.2.0' is deprecated\n"
                                    "hint: install a newer version, such as 'gcc@16.2.0'\n"),
              std::string::npos)
        << built.stderrText;
}

/**
 * Running builds first, so it warns of a deprecated toolchain as a build does.
 */
TEST_F(CliE2ETest, RunWarnsOfADeprecatedToolchain)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    const ToolchainServer server("gcc", { { .version = "15.2.0", .status = "deprecated", .ingot = compilerIngot(compiler) } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    ASSERT_EQ(runScrap({ "new", "hello" }, {}, _root).exitCode, 0);

    auto ran = runScrap({ "run" }, { realCompiler(), server.indexVariable() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(ran.exitCode, 0) << ran.stderrText;
    EXPECT_NE(ran.stderrText.find("Using the toolchain 'gcc@15.2.0' (from the global default)\n"
                                  "warning: 'gcc@15.2.0' is deprecated\n"),
              std::string::npos)
        << ran.stderrText;
}

/**
 * A toolchain the saved copy of the index no longer provides still builds,
 * with a warning read from that copy alone: the index is not fetched again.
 */
TEST_F(CliE2ETest, BuildWarnsOfAToolchainNoLongerProvidedWithoutFetchingTheIndex)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot(compiler) } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    server.offer("gcc", { { .version = "15.2.0", .status = "disabled", .hasIngot = false } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);
    server.failIndex();
    const std::size_t requestsBefore = server.requests();
    ASSERT_EQ(runScrap({ "new", "hello" }, {}, _root).exitCode, 0);

    auto built = runScrap({ "build" }, { realCompiler(), server.indexVariable() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_NE(built.stderrText.find("Using the toolchain 'gcc@15.2.0' (from the global default)\n"
                                    "warning: 'gcc@15.2.0' is no longer provided\n"),
              std::string::npos)
        << built.stderrText;
    EXPECT_EQ(built.stderrText.find("hint:"), std::string::npos) << built.stderrText;
    EXPECT_EQ(server.requests(), requestsBefore);
}

/**
 * Without a saved copy of the index, a build says nothing of the status of
 * its toolchain.
 */
TEST_F(CliE2ETest, BuildWarnsOfNothingWithoutASavedIndex)
{
    const std::string compiler = "#!/bin/sh\nexec '" + std::string{ SCRAP_TEST_CXX } + "' \"$@\"\n";
    const ToolchainServer server("gcc", { { .version = "15.2.0", .status = "deprecated", .ingot = compilerIngot(compiler) } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    std::filesystem::remove_all(_root / "index");
    ASSERT_EQ(runScrap({ "new", "hello" }, {}, _root).exitCode, 0);

    auto built = runScrap({ "build" }, { realCompiler(), server.indexVariable() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_EQ(built.stderrText.find("warning:"), std::string::npos) << built.stderrText;
}

/**
 * The installed toolchains are listed with the global default marked and,
 * in a project, the one it uses marked with where it was named; outside a
 * project there is nothing used here to mark.
 */
TEST_F(CliE2ETest, ListsTheDefaultAndTheToolchainTheProjectUses)
{
    installToolchain("gcc", "15.2.0");
    installToolchain("gcc", "16.2.0");
    ASSERT_EQ(runScrap({ "toolchain", "select", "gcc@16.2.0" }, {}, _root).exitCode, 0);
    writeFile("hello/scrap.toml", std::string{ ValidManifest } + "[toolchain]\nname = \"gcc@15.2.0\"\n");
    std::filesystem::create_directories(_root / "empty");
    const std::string noSystemCompiler = "PATH=" + (_root / "empty").string();

    auto inProject = runScrap({ "toolchain", "list" }, { noSystemCompiler }, _root / "hello");
    EXPECT_EQ(inProject.exitCode, 0) << inProject.stderrText;
    EXPECT_EQ(inProject.stdoutText,
              "TOOLCHAIN   DEFAULT  USED HERE\n"
              "gcc@15.2.0           from scrap.toml\n"
              "gcc@16.2.0  yes\n");
    EXPECT_EQ(inProject.stderrText, "");

    auto outside = runScrap({ "toolchain", "list" }, { noSystemCompiler }, _root);
    EXPECT_EQ(outside.exitCode, 0) << outside.stderrText;
    EXPECT_EQ(outside.stdoutText,
              "TOOLCHAIN   DEFAULT\n"
              "gcc@15.2.0\n"
              "gcc@16.2.0  yes\n");
    EXPECT_EQ(outside.stderrText, "");
}

/**
 * The system's compiler comes first, with its path, and is the one used
 * where nothing names a toolchain, as a build would find it.
 */
TEST_F(CliE2ETest, ListsTheSystemCompilerFirst)
{
    installToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", ValidManifest);
    const std::string compiler = dummyCompiler();
    const std::string name = "system (" + compiler.substr(std::string_view{ "CXX=" }.size()) + ")";
    const std::string headingGap(name.size() - std::string_view{ "TOOLCHAIN" }.size(), ' ');

    auto result = runScrap({ "toolchain", "list" }, { compiler }, _root / "hello");

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText,
              "TOOLCHAIN" + headingGap + "  DEFAULT  USED HERE\n"
                  + name + "           from CXX\n"
                  + "gcc@15.2.0\n");
}

/**
 * The listing stays as it is, and each installed toolchain the saved copy of
 * the index no longer offers as it did is warned of after it, in its order.
 */
TEST_F(CliE2ETest, ListWarnsOfInstalledToolchainsTheIndexNoLongerOffers)
{
    installToolchain("gcc", "15.2.0");
    installToolchain("gcc", "16.2.0");
    installToolchain("gcc", "17.1.0");
    const ToolchainServer server("gcc",
                                 { { .version = "15.2.0", .status = "deprecated", .ingot = compilerIngot() },
                                   { .version = "16.2.0", .status = "disabled", .hasIngot = false },
                                   { .version = "17.1.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "toolchain", "list" }, { "PATH=" + (_root / "empty").string(), server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText,
              "TOOLCHAIN   DEFAULT\n"
              "gcc@15.2.0\n"
              "gcc@16.2.0\n"
              "gcc@17.1.0\n");
    EXPECT_EQ(result.stderrText,
              "warning: 'gcc@15.2.0' is deprecated\n"
              "hint: install a newer version, such as 'gcc@17.1.0'\n"
              "warning: 'gcc@16.2.0' is no longer provided\n"
              "hint: install another version, such as 'gcc@17.1.0'\n");
}

/**
 * A toolchain the project names that is not installed is added at the end,
 * so the listing shows where a build here would stop.
 */
TEST_F(CliE2ETest, ListsTheToolchainAProjectNamesThatIsNotInstalled)
{
    installToolchain("gcc", "16.2.0");
    writeFile("hello/scrap.toml", std::string{ ValidManifest } + "[toolchain]\nname = \"gcc@15.2.0\"\n");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "toolchain", "list" }, { "PATH=" + (_root / "empty").string() }, _root / "hello");

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText,
              "TOOLCHAIN   DEFAULT  USED HERE\n"
              "gcc@16.2.0\n"
              "gcc@15.2.0           from scrap.toml, not installed\n");
}

/**
 * With nothing installed and no compiler on the system there is nothing to
 * choose from, which is said with how to install one, and is no failure.
 */
TEST_F(CliE2ETest, SaysThereIsNoToolchainToList)
{
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "toolchain", "list" }, { "PATH=" + (_root / "empty").string() }, _root);

    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText,
              "no toolchain is installed\n"
              "hint: run 'scrap toolchain install <toolchain>', such as 'gcc'\n");
}

/**
 * A CXX that cannot be run is warned about, as a build reports it, and the
 * system's compiler is left out of the listing.
 */
TEST_F(CliE2ETest, WarnsAboutACxxThatCannotBeRunAndListsTheRest)
{
    installToolchain("gcc", "15.2.0");

    auto result = runScrap({ "toolchain", "list" }, { "CXX=no-such-c++" }, _root);

    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.stdoutText,
              "TOOLCHAIN   DEFAULT\n"
              "gcc@15.2.0\n");
    EXPECT_EQ(result.stderrText,
              "warning: CXX names 'no-such-c++', which cannot be run\n"
              "hint: set CXX to the path of a compiler, or unset it to search for one\n");
}

/**
 * What names the default or the toolchain used here and cannot be read is
 * warned about, as a build reports it, and the rest is listed unmarked.
 */
TEST_F(CliE2ETest, ListsTheRestWhenANameCannotBeRead)
{
    installToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", ValidManifest);
    _temp->writeFile("config.toml", "not = toml =");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "toolchain", "list" }, { "PATH=" + (_root / "empty").string(), "SCRAP_TOOLCHAIN=gcc@" }, _root / "hello");

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText,
              "TOOLCHAIN   DEFAULT  USED HERE\n"
              "gcc@15.2.0\n");
    EXPECT_NE(result.stderrText.find(": warning: "), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("warning: SCRAP_TOOLCHAIN holds 'gcc@'"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("error:"), std::string::npos) << result.stderrText;
}

/**
 * A scrap.toml that cannot be read is warned about as a build reports it,
 * and the toolchains are listed with nothing marked as used here.
 */
TEST_F(CliE2ETest, ListsTheToolchainsInAProjectItCannotRead)
{
    installToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", "[package\n");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "toolchain", "list" }, { "PATH=" + (_root / "empty").string() }, _root / "hello");

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText,
              "TOOLCHAIN   DEFAULT  USED HERE\n"
              "gcc@15.2.0\n");
    EXPECT_NE(result.stderrText.find("scrap.toml:1:"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find(": warning: "), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("error:"), std::string::npos) << result.stderrText;
}

/**
 * An installed toolchain that cannot be looked at stays in the listing, with
 * a warning that says why.
 */
TEST_F(CliE2ETest, ListsAToolchainThatCannotBeCheckedWithAWarning)
{
    installToolchain("gcc", "14.2.0");
    // A link to itself cannot be followed even by a user every permission lets in.
    const std::filesystem::path directory = _root / "toolchains/gcc/15.2.0" / hostDirectoryName();
    std::filesystem::create_directories(directory.parent_path());
    std::filesystem::create_directory_symlink(directory.filename(), directory);

    auto result = runScrap({ "toolchain", "list" }, {}, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stdoutText.find("gcc@14.2.0"), std::string::npos) << result.stdoutText;
    EXPECT_NE(result.stdoutText.find("gcc@15.2.0"), std::string::npos) << result.stdoutText;
    const std::string warning = "warning: cannot use the installed toolchain: '" + (directory / ".scrap-toolchain.toml").string() + "' cannot be checked: ";
    EXPECT_NE(result.stderrText.find(warning), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("gcc/14.2.0"), std::string::npos) << result.stderrText;
}

/**
 * Installed toolchains that cannot be listed stop the listing, rather than
 * being shown as none.
 */
TEST_F(CliE2ETest, StopsWhenTheInstalledToolchainsCannotBeListed)
{
    // A link to itself fails to list even for a user every permission lets in.
    std::filesystem::create_directory_symlink("toolchains", _root / "toolchains");

    auto result = runScrap({ "toolchain", "list" }, {}, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText.rfind("error: cannot list '", 0), 0U) << result.stderrText;
    EXPECT_NE(result.stderrText.find("hint: check the permissions of the path\n"), std::string::npos) << result.stderrText;
}

namespace {

/** @p text with each time in UTC written as <time>. */
std::string withoutTimes(const std::string& text)
{
    static const std::regex Time{ R"([0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z)" };
    return std::regex_replace(text, Time, "<time>");
}

}  // anonymous namespace

/**
 * With no copy saved before, the first index is told by how many toolchains
 * the host can install from it.
 */
TEST_F(CliE2ETest, UpdateCountsWhatTheHostCanInstallFromTheFirstIndex)
{
    const ToolchainServer server("gcc", { { .version = "15.1.0", .ingot = compilerIngot() }, { .version = "15.2.0", .status = "disabled", .ingot = compilerIngot() } });

    auto result = runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(withoutTimes(result.stdoutText), "fetched the toolchain index at <time>: 1 toolchain for " + hostDirectoryName() + "\n");
    EXPECT_EQ(result.stderrText, "");
    EXPECT_FALSE(readFile("index/toolchain.toml").empty());
}

/**
 * An update tells what is new and what changed since the index was last
 * fetched, here by install, and leaves what is installed and the default
 * alone. Updated again, it says that nothing changed.
 */
TEST_F(CliE2ETest, UpdateTellsWhatChangedAndLeavesTheInstalledToolchainsAlone)
{
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot("the installed compiler") } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    const std::string defaultBefore = readFile("config.toml");
    ASSERT_NE(defaultBefore.find("gcc@15.2.0"), std::string::npos) << defaultBefore;
    server.offer("gcc", { { .version = "15.2.0", .status = "deprecated", .ingot = compilerIngot() }, { .version = "16.1.0", .ingot = compilerIngot() } });

    auto changed = runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root);
    EXPECT_EQ(changed.exitCode, 0) << changed.stderrText;
    EXPECT_EQ(withoutTimes(changed.stdoutText),
              "fetched the toolchain index at <time>\n"
              "new:\n"
              "  gcc@16.1.0\n"
              "changed:\n"
              "  gcc@15.2.0  active -> deprecated\n");
    EXPECT_EQ(changed.stderrText, "");
    EXPECT_EQ(readFile("toolchains/gcc/15.2.0/" + hostDirectoryName() + "/bin/g++"), "the installed compiler");
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains/gcc/16.1.0"));
    EXPECT_EQ(readFile("config.toml"), defaultBefore);

    auto again = runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root);
    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(withoutTimes(again.stdoutText), "fetched the toolchain index at <time>; nothing has changed for " + hostDirectoryName() + "\n");
}

/**
 * An index that cannot be fetched fails the update with what to do about
 * it, and the copy fetched before is kept as it was.
 */
TEST_F(CliE2ETest, UpdateFailsAndKeepsTheCopyWhenTheIndexCannotBeFetched)
{
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);
    const std::string copyBefore = readFile("index/toolchain.toml");
    server.failIndex();

    auto result = runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_TRUE(result.stderrText.starts_with("error: cannot fetch the toolchain index: ")) << result.stderrText;
    EXPECT_NE(withoutTimes(result.stderrText).find("\nhint: the copy fetched at <time> is kept as it was\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(lastLineOf(result.stderrText), "hint: check the network connection and run the command again") << result.stderrText;
    EXPECT_EQ(readFile("index/toolchain.toml"), copyBefore);
}

/**
 * A saved copy in a format this scrap cannot read does not hide why the index
 * cannot be fetched.
 */
TEST_F(CliE2ETest, UpdateSaysWhyTheIndexCannotBeFetchedWhenTheSavedCopyCannotBeRead)
{
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);
    writeFile("index/toolchain.toml", "[index]\nschema_version = 2\nchannel = 'official'\n");
    server.failIndex();

    auto result = runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_TRUE(result.stderrText.starts_with("error: cannot fetch the toolchain index: ")) << result.stderrText;
    EXPECT_EQ(lastLineOf(result.stderrText), "hint: check the network connection and run the command again") << result.stderrText;
    EXPECT_EQ(std::ranges::count(result.stderrText, '\n'), 2) << result.stderrText;
}

/**
 * An update whose index cannot be saved fails, since saving it is what an
 * update is for.
 */
TEST_F(CliE2ETest, UpdateFailsWhenTheIndexCannotBeSaved)
{
    ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    writeFile("index/toolchain.toml/in-the-way", "");

    auto result = runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_TRUE(result.stderrText.starts_with("error: cannot save the toolchain index to '" + (_root / "index/toolchain.toml").string() + "': ")) << result.stderrText;
}

TEST_F(CliE2ETest, UpdateFailsWhenTheIndexCannotBeFetchedAndNoCopyIsSaved)
{
    ToolchainServer server("gcc", {});
    server.failIndex();

    auto result = runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_TRUE(result.stderrText.starts_with("error: cannot fetch the toolchain index: ")) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("copy"), std::string::npos) << result.stderrText;
}

namespace {

/** Whether @p text holds @p line as a line of its own. */
bool hasLine(const std::string& text, const std::string& line)
{
    return ("\n" + text).find("\n" + line + "\n") != std::string::npos;
}

}  // anonymous namespace

/**
 * An installed toolchain is told with where it came from, when it was
 * installed, where it is, what it is made of and how it is chosen here.
 */
TEST_F(CliE2ETest, InfoTellsAnInstalledToolchainAndHowItIsChosen)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "install", "gcc@15.2.0" }, { server.indexVariable() }, _root).exitCode, 0);
    writeFile("hello/scrap.toml", std::string{ ValidManifest } + "[toolchain]\nname = \"gcc@15\"\n");
    std::filesystem::create_directories(_root / "empty");
    const std::string directory = (_root / "toolchains/gcc/15.2.0" / hostDirectoryName()).string();
    const std::string url = server.indexVariable().substr(std::string_view{ "SCRAP_TOOLCHAIN_INDEX=" }.size());

    auto result = runScrap({ "toolchain", "info", "gcc@15" }, { "PATH=" + (_root / "empty").string() }, _root / "hello");

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText, "");
    const std::string text = withoutTimes(result.stdoutText);
    EXPECT_TRUE(text.starts_with("name:")) << text;
    EXPECT_TRUE(hasLine(text, "name:               gcc@15.2.0")) << text;
    EXPECT_TRUE(hasLine(text, "installed:          yes")) << text;
    EXPECT_TRUE(hasLine(text, "directory:          " + directory)) << text;
    EXPECT_TRUE(hasLine(text, "source:             " + url.substr(0, url.size() - IndexPath.size()) + "/ingot-15.2.0")) << text;
    EXPECT_TRUE(hasLine(text, "integrity:          " + sha256Of(compilerIngot()))) << text;
    EXPECT_TRUE(hasLine(text, "installed at:       <time>")) << text;
    EXPECT_TRUE(hasLine(text, "compiler:           " + directory + "/bin/g++")) << text;
    EXPECT_TRUE(hasLine(text, "default:            yes")) << text;
    EXPECT_TRUE(hasLine(text, "used here:          from scrap.toml")) << text;
}

/**
 * A toolchain an earlier scrap installed says that where it came from and
 * when it was installed were not recorded, with how to record them, and is
 * no failure.
 */
TEST_F(CliE2ETest, InfoSaysWhatAnEarlierScrapDidNotRecord)
{
    installToolchain("gcc", "15.2.0");

    auto result = runScrap({ "toolchain", "info", "gcc@15.2.0" }, {}, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(hasLine(result.stdoutText, "source:             not recorded")) << result.stdoutText;
    EXPECT_TRUE(hasLine(result.stdoutText, "installed at:       not recorded")) << result.stdoutText;
    EXPECT_FALSE(hasLine(result.stdoutText, "used here")) << result.stdoutText;
    EXPECT_EQ(result.stderrText, "hint: reinstall it with 'scrap toolchain install --force gcc@15.2.0' to record them\n");
}

/**
 * The details of an installed toolchain stay as they are, and a warning read
 * from the saved copy of the index follows them, before any hint of them.
 */
TEST_F(CliE2ETest, InfoWarnsOfAnInstalledToolchainNoLongerProvided)
{
    installToolchain("gcc", "15.2.0");
    const ToolchainServer server("gcc", { { .version = "15.2.0", .status = "disabled", .hasIngot = false } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);

    auto result = runScrap({ "toolchain", "info", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(hasLine(result.stdoutText, "installed:          yes")) << result.stdoutText;
    EXPECT_FALSE(hasLine(result.stdoutText, "status")) << result.stdoutText;
    EXPECT_EQ(result.stderrText,
              "warning: 'gcc@15.2.0' is no longer provided\n"
              "hint: reinstall it with 'scrap toolchain install --force gcc@15.2.0' to record them\n");
}

/**
 * A toolchain that is not installed is told as the saved copy of the index
 * holds it, without fetching the index again.
 */
TEST_F(CliE2ETest, InfoTellsAToolchainNotInstalledFromTheSavedIndex)
{
    ToolchainServer server("gcc", { { .version = "15.1.0", .ingot = compilerIngot() }, { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);
    server.failIndex();
    const std::size_t requestsBefore = server.requests();

    auto result = runScrap({ "toolchain", "info", "gcc@15" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText, "");
    const std::string text = withoutTimes(result.stdoutText);
    EXPECT_TRUE(text.starts_with("name:              gcc@15.2.0\n"
                                 "installed:         no\n"
                                 "status:            active\n"
                                 "compiler:          g++\n"
                                 "source:            "))
        << text;
    EXPECT_TRUE(text.ends_with("/ingot-15.2.0\n"
                               "integrity:         "
                               + sha256Of(compilerIngot())
                               + "\n"
                                 "index fetched at:  <time>\n"
                                 "default:           no\n"))
        << text;
    EXPECT_EQ(server.requests(), requestsBefore);
}

/**
 * A toolchain that is not installed is marked as used here when what the
 * project names leads to it, as install would choose it, and not otherwise.
 */
TEST_F(CliE2ETest, InfoTellsThatAProjectNamesAToolchainNotInstalled)
{
    const ToolchainServer server("gcc", { { .version = "15.1.0", .ingot = compilerIngot() }, { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);
    writeFile("hello/scrap.toml", std::string{ ValidManifest } + "[toolchain]\nname = \"gcc@15\"\n");
    std::filesystem::create_directories(_root / "empty");

    auto named = runScrap({ "toolchain", "info", "gcc@15.2.0" }, { server.indexVariable(), "PATH=" + (_root / "empty").string() }, _root / "hello");
    auto older = runScrap({ "toolchain", "info", "gcc@15.1.0" }, { server.indexVariable(), "PATH=" + (_root / "empty").string() }, _root / "hello");

    EXPECT_EQ(named.exitCode, 0) << named.stderrText;
    EXPECT_TRUE(hasLine(named.stdoutText, "used here:         from scrap.toml")) << named.stdoutText;
    EXPECT_EQ(older.exitCode, 0) << older.stderrText;
    EXPECT_TRUE(hasLine(older.stdoutText, "used here:         no")) << older.stdoutText;
}

/**
 * When the project here cannot be read, whether a toolchain is used here
 * is unknown, and is said to be.
 */
TEST_F(CliE2ETest, InfoSaysItIsUnknownWhetherAToolchainIsUsedInAProjectItCannotRead)
{
    installToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", "[package\n");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "toolchain", "info", "gcc@15.2.0" }, { "PATH=" + (_root / "empty").string() }, _root / "hello");

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(hasLine(result.stdoutText, "used here:          unknown")) << result.stdoutText;
    EXPECT_NE(result.stderrText.find(": warning: "), std::string::npos) << result.stderrText;
}

/**
 * A version the index holds and the host cannot install is told with why.
 */
TEST_F(CliE2ETest, InfoTellsWhyAToolchainInTheIndexCannotBeInstalledHere)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() }, { .version = "15.3.0", .status = "disabled", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);

    auto result = runScrap({ "toolchain", "info", "gcc@15.3.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(hasLine(result.stdoutText, "status:                    disabled")) << result.stdoutText;
    EXPECT_TRUE(hasLine(result.stdoutText, "cannot be installed here:  no longer provided")) << result.stdoutText;
}

TEST_F(CliE2ETest, InfoFailsForAToolchainNeitherInstalledNorInTheIndex)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);

    auto result = runScrap({ "toolchain", "info", "gcc@1.0.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText,
              "error: 'gcc@1.0.0' is neither installed nor in the toolchain index\n"
              "hint: run 'scrap toolchain update' to fetch the latest index\n");
}

TEST_F(CliE2ETest, InfoAsksForAnUpdateWhenNoIndexIsSaved)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });

    auto result = runScrap({ "toolchain", "info", "gcc@15.2.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText,
              "error: 'gcc@15.2.0' is not installed, and the toolchain index has not been fetched\n"
              "hint: run 'scrap toolchain update' to fetch it\n");
    EXPECT_EQ(server.requests(), 0U);
}

TEST_F(CliE2ETest, InfoTellsTheSystemCompilerAndHowItWasFound)
{
    const std::string compiler = dummyCompiler();
    const std::string path = compiler.substr(std::string_view{ "CXX=" }.size());

    auto result = runScrap({ "toolchain", "info", "system" }, { compiler }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText,
              "name:      system\n"
              "found:     yes\n"
              "compiler:  "
                  + path
                  + " (from CXX)\n"
                    "default:   no\n");
}

/**
 * A system without a compiler is reported as a build reports it.
 */
TEST_F(CliE2ETest, InfoReportsASystemWithoutACompiler)
{
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "toolchain", "info", "system" }, { "PATH=" + (_root / "empty").string() }, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText,
              "error: no C++ compiler found\n"
              "hint: install a C++ compiler, or set CXX to the one to use\n");
}

/**
 * One version is taken away, and another version of the family stays and
 * can still be used.
 */
TEST_F(CliE2ETest, UninstallTakesAwayOneVersionAndLeavesTheOthers)
{
    installToolchain("gcc", "15.2.0");
    installToolchain("gcc", "16.2.0");
    const std::filesystem::path directory = _root / "toolchains/gcc/15.2.0" / hostDirectoryName();

    auto result = runScrap({ "toolchain", "uninstall", "gcc@15.2.0" }, {}, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText, "Uninstalled 'gcc@15.2.0' from '" + directory.string() + "'\n");
    EXPECT_FALSE(std::filesystem::exists(directory));
    EXPECT_EQ(runScrap({ "toolchain", "info", "gcc@16.2.0" }, {}, _root).exitCode, 0);
    EXPECT_EQ(runScrap({ "toolchain", "uninstall", "gcc@15.2.0" }, {}, _root).exitCode, 1);
}

/**
 * Taking away the global default unselects it, and says so.
 */
TEST_F(CliE2ETest, UninstallUnselectsTheGlobalDefault)
{
    installToolchain("gcc", "16.2.0");
    ASSERT_EQ(runScrap({ "toolchain", "select", "gcc@16.2.0" }, {}, _root).exitCode, 0);
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "toolchain", "uninstall", "gcc@16.2.0" }, {}, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(lastLineOf(result.stderrText), "Unselected 'gcc@16.2.0'; no toolchain is selected globally") << result.stderrText;
    EXPECT_EQ(readFile("config.toml").find("toolchain"), std::string::npos) << readFile("config.toml");
    auto listed = runScrap({ "toolchain", "list" }, { "PATH=" + (_root / "empty").string() }, _root);
    EXPECT_EQ(listed.stdoutText.find("yes"), std::string::npos) << listed.stdoutText;
}

/**
 * A global default that still leads to a version left stays, and where it
 * leads now is said.
 */
TEST_F(CliE2ETest, UninstallTellsWhereTheGlobalDefaultLeadsNow)
{
    installToolchain("gcc", "15.2.0");
    installToolchain("gcc", "16.2.0");
    writeFile("config.toml", "[defaults]\ntoolchain = 'gcc'\n");

    auto result = runScrap({ "toolchain", "uninstall", "gcc@16.2.0" }, {}, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(lastLineOf(result.stderrText), "The global default 'gcc' now leads to 'gcc@15.2.0'") << result.stderrText;
    EXPECT_NE(readFile("config.toml").find("toolchain = 'gcc'"), std::string::npos) << readFile("config.toml");
}

/**
 * When what the project names leads to nothing installed any more, builds
 * there are said to stop, with how to go on.
 */
TEST_F(CliE2ETest, UninstallWarnsThatBuildsInTheProjectStop)
{
    installToolchain("gcc", "16.2.0");
    writeFile("hello/scrap.toml", std::string{ ValidManifest } + "[toolchain]\nname = \"gcc@16\"\n");

    auto result = runScrap({ "toolchain", "uninstall", "gcc@16.2.0" }, {}, _root / "hello");

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(result.stderrText.ends_with("warning: scrap.toml names 'gcc@16', which is no longer installed; builds here stop until it is installed again\n"
                                            "hint: run 'scrap toolchain install gcc@16'\n"))
        << result.stderrText;
}

/**
 * When SCRAP_TOOLCHAIN leads to another version left, builds here use it,
 * and that is said.
 */
TEST_F(CliE2ETest, UninstallTellsWhatBuildsHereUseNow)
{
    installToolchain("gcc", "15.2.0");
    installToolchain("gcc", "16.2.0");

    auto result = runScrap({ "toolchain", "uninstall", "gcc@16.2.0" }, { "SCRAP_TOOLCHAIN=gcc" }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(lastLineOf(result.stderrText), "SCRAP_TOOLCHAIN names 'gcc', which now leads to 'gcc@15.2.0'") << result.stderrText;
}

/**
 * The system's compiler, a toolchain that is not installed, and a
 * specifier naming more than one installed version are refused, and
 * nothing is taken away.
 */
TEST_F(CliE2ETest, UninstallRefusesWhatItCannotTakeAway)
{
    installToolchain("gcc", "15.1.0");
    installToolchain("gcc", "15.2.0");

    auto system = runScrap({ "toolchain", "uninstall", "system" }, {}, _root);
    auto absent = runScrap({ "toolchain", "uninstall", "gcc@14.2.0" }, {}, _root);
    auto many = runScrap({ "toolchain", "uninstall", "gcc@15" }, {}, _root);

    EXPECT_EQ(system.exitCode, 1);
    EXPECT_EQ(system.stderrText, "error: 'system' cannot be uninstalled; it is the system's compiler, which scrap does not install\n");
    EXPECT_EQ(absent.exitCode, 1);
    EXPECT_EQ(absent.stderrText,
              "error: toolchain 'gcc@14.2.0' is not installed\n"
              "hint: run 'scrap toolchain list' to see what is installed\n");
    EXPECT_EQ(many.exitCode, 1);
    EXPECT_EQ(many.stderrText,
              "error: 'gcc@15' names more than one installed toolchain: gcc@15.1.0, gcc@15.2.0\n"
              "hint: name one with its full version, as in 'scrap toolchain uninstall gcc@15.2.0'\n");
    EXPECT_TRUE(std::filesystem::exists(_root / "toolchains/gcc/15.1.0" / hostDirectoryName()));
    EXPECT_TRUE(std::filesystem::exists(_root / "toolchains/gcc/15.2.0" / hostDirectoryName()));
}

/**
 * A global default that cannot be read stops the uninstall before anything
 * is taken away.
 */
TEST_F(CliE2ETest, UninstallTakesNothingAwayWhenTheGlobalDefaultCannotBeRead)
{
    installToolchain("gcc", "15.2.0");
    writeFile("config.toml", "[defaults\n");

    auto result = runScrap({ "toolchain", "uninstall", "gcc@15.2.0" }, {}, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stderrText.starts_with((_root / "config.toml").string() + ":")) << result.stderrText;
    EXPECT_NE(result.stderrText.find(": error: "), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("Uninstalled"), std::string::npos) << result.stderrText;
    EXPECT_TRUE(std::filesystem::exists(_root / "toolchains/gcc/15.2.0" / hostDirectoryName()));
}

/**
 * What cannot be deleted is left below the work directory and pointed at,
 * and the toolchain is uninstalled all the same.
 */
TEST_F(CliE2ETest, UninstallPointsAtWhatItCouldNotDelete)
{
    installToolchain("gcc", "15.2.0");
    const std::filesystem::path locked = _root / "toolchains/gcc/15.2.0" / hostDirectoryName() / "bin";
    std::error_code ec;
    std::filesystem::permissions(locked, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec, ec);
    ASSERT_FALSE(ec) << ec.message();
    // A user who writes the directory anyway, root among them, cannot observe
    // the failure; the fixture is restored before skipping so it can be removed.
    if (std::ofstream{ locked / "probe" }) {
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all, ec);
        GTEST_SKIP() << "this user writes a directory with no write permission";
    }

    auto result = runScrap({ "toolchain", "uninstall", "gcc@15.2.0" }, {}, _root);

    const std::string prefix = "warning: could not delete everything in '" + (_root / "toolchains/.work").string() + "/uninstall-";
    const std::string lastLine = lastLineOf(result.stderrText);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(lastLine.starts_with(prefix)) << result.stderrText;
    EXPECT_TRUE(lastLine.ends_with("'; it can be removed by hand")) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains/gcc/15.2.0" / hostDirectoryName()));
    for (const auto& entry : std::filesystem::recursive_directory_iterator(_root / "toolchains/.work", ec)) {
        std::filesystem::permissions(entry.path(), std::filesystem::perms::owner_all, ec);
    }
}

/**
 * When the project here cannot be read, uninstall warns of it as a listing
 * does, since whether builds here stop is then unknown.
 */
TEST_F(CliE2ETest, UninstallWarnsOfAProjectItCannotRead)
{
    installToolchain("gcc", "15.2.0");
    writeFile("hello/scrap.toml", "[package\n");

    auto result = runScrap({ "toolchain", "uninstall", "gcc@15.2.0" }, {}, _root / "hello");

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("scrap.toml:1:"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find(": warning: "), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("error:"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("hint:"), std::string::npos) << result.stderrText;
    EXPECT_EQ(std::ranges::count(result.stderrText, '\n'), 2) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "toolchains/gcc/15.2.0" / hostDirectoryName()));
}

/**
 * The toolchains of the saved index the host can install are listed from
 * the newest, marked as installed or not, with when the index was fetched,
 * and the index is not fetched again.
 */
TEST_F(CliE2ETest, ListsTheToolchainsOfTheIndexTheHostCanInstall)
{
    ToolchainServer server("gcc", { { .version = "15.1.0", .ingot = compilerIngot() }, { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);
    installToolchain("gcc", "15.2.0");
    server.failIndex();
    const std::size_t requestsBefore = server.requests();

    auto result = runScrap({ "toolchain", "list", "--remote" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText, "");
    EXPECT_EQ(withoutTimes(result.stdoutText),
              "TOOLCHAIN   STATUS  INSTALLED\n"
              "gcc@15.2.0  active  yes\n"
              "gcc@15.1.0  active\n"
              "\n"
              "index fetched at <time>\n");
    EXPECT_EQ(server.requests(), requestsBefore);
}

/**
 * The copy scrap 0.7.1 and earlier saved of the official index, which was
 * served elsewhere then, is read without fetching it again.
 */
TEST_F(CliE2ETest, ReadsTheCopyOfTheOfficialIndexAnEarlierScrapSaved)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);
    writeFile("index/toolchain.toml.source", "https://raw.githubusercontent.com/skipbit/scrap-toolchain/main/index.toml\n");

    auto result = runScrap({ "toolchain", "list", "--remote" }, {}, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stdoutText.find("gcc@15.2.0"), std::string::npos) << result.stdoutText;
}

/**
 * Asked for all, what the host cannot install is listed too, with why.
 */
TEST_F(CliE2ETest, ListsEveryToolchainOfTheIndexWithWhyTheHostCannotInstallIt)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() }, { .version = "15.3.0", .status = "disabled", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);

    auto installable = runScrap({ "toolchain", "list", "--remote" }, { server.indexVariable() }, _root);
    auto all = runScrap({ "toolchain", "list", "--remote", "--all" }, { server.indexVariable() }, _root);

    EXPECT_EQ(installable.exitCode, 0) << installable.stderrText;
    EXPECT_FALSE(hasLine(installable.stdoutText, "gcc@15.3.0  disabled")) << installable.stdoutText;
    EXPECT_EQ(all.exitCode, 0) << all.stderrText;
    EXPECT_TRUE(all.stdoutText.starts_with("TOOLCHAIN   STATUS    INSTALLED  NOTE\n"
                                           "gcc@15.3.0  disabled             no longer provided\n"
                                           "gcc@15.2.0  active\n"))
        << all.stdoutText;
}

/**
 * When nothing in the index can be installed on the host, that is said
 * with how to list it all, and is no failure.
 */
/**
 * A version needing a newer scrap is not read as far as its status, so
 * neither the listing nor info tells one for it.
 */
TEST_F(CliE2ETest, TellsNoStatusForAToolchainNeedingANewerScrap)
{
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = compilerIngot() }, { .version = "16.1.0", .ingot = compilerIngot(), .extraToolchainKeys = "min_scrap_version = '999.0.0'\n" } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);

    auto listed = runScrap({ "toolchain", "list", "--remote", "--all" }, { server.indexVariable() }, _root);
    auto info = runScrap({ "toolchain", "info", "gcc@16.1.0" }, { server.indexVariable() }, _root);

    EXPECT_EQ(listed.exitCode, 0) << listed.stderrText;
    EXPECT_TRUE(listed.stdoutText.starts_with("TOOLCHAIN   STATUS  INSTALLED  NOTE\n"
                                              "gcc@16.1.0                     needs scrap 999.0.0 or later\n"
                                              "gcc@15.2.0  active\n"))
        << listed.stdoutText;
    EXPECT_EQ(info.exitCode, 0) << info.stderrText;
    EXPECT_EQ(info.stdoutText.find("status:"), std::string::npos) << info.stdoutText;
    EXPECT_TRUE(hasLine(info.stdoutText, "cannot be installed here:  needs scrap 999.0.0 or later")) << info.stdoutText;
}

TEST_F(CliE2ETest, SaysNothingOfTheIndexCanBeInstalledHere)
{
    const ToolchainServer server("gcc", { { .version = "15.3.0", .status = "disabled", .ingot = compilerIngot() } });
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);

    auto result = runScrap({ "toolchain", "list", "--remote" }, { server.indexVariable() }, _root);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText,
              "no toolchain in the index can be installed on " + hostDirectoryName() + "\n"
                                                                                       "hint: run 'scrap toolchain list --remote --all' to list them all\n");
}

/**
 * An index that lists no toolchain says so, rather than sending to --all.
 */
TEST_F(CliE2ETest, SaysTheIndexListsNoToolchain)
{
    const ToolchainServer server("gcc", {});
    ASSERT_EQ(runScrap({ "toolchain", "update" }, { server.indexVariable() }, _root).exitCode, 0);

    auto installable = runScrap({ "toolchain", "list", "--remote" }, { server.indexVariable() }, _root);
    auto all = runScrap({ "toolchain", "list", "--remote", "--all" }, { server.indexVariable() }, _root);

    EXPECT_EQ(installable.exitCode, 0) << installable.stderrText;
    EXPECT_EQ(installable.stdoutText, "");
    EXPECT_EQ(installable.stderrText, "the toolchain index lists no toolchain\n");
    EXPECT_EQ(all.exitCode, 0) << all.stderrText;
    EXPECT_EQ(all.stdoutText, "");
    EXPECT_EQ(all.stderrText, "the toolchain index lists no toolchain\n");
}

TEST_F(CliE2ETest, ListRemoteAsksForAnUpdateWhenNoIndexIsSaved)
{
    auto result = runScrap({ "toolchain", "list", "--remote" }, {}, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText,
              "error: the toolchain index has not been fetched\n"
              "hint: run 'scrap toolchain update' to fetch it\n");
}

TEST_F(CliE2ETest, ListRefusesAllWithoutRemote)
{
    installToolchain("gcc", "15.2.0");

    auto result = runScrap({ "toolchain", "list", "--all" }, {}, _root);

    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stdoutText, "");
    EXPECT_EQ(result.stderrText,
              "error: '--all' is used with '--remote'\n"
              "hint: run 'scrap toolchain list --remote --all'\n");
}

/**
 * A .c source is compiled as C by the C compiler CC names, against C17 by
 * default, and links with the C++ sources. The C source declares a variable
 * named new, which C++ would reject.
 */
TEST_F(CliE2ETest, RunBuildsCSourcesWithTheCCompiler)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/answer.c", "int answer(void) { int new = 42; return new; }\n");
    writeFile("src/main.cpp", "#include <cstdio>\nextern \"C\" int answer(void);\nint main() { std::printf(\"%d\\n\", answer()); }\n");

    auto result = runScrap({ "run" }, { realCompiler(), realCCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "42\n");
    const std::string compilerLine = std::string{ "Using the system compiler '" } + SCRAP_TEST_CXX + "' (from CXX)\n";
    const std::string cCompilerLine = std::string{ "Using the system C compiler '" } + SCRAP_TEST_CC + "' (from CC)\n";
    EXPECT_NE(result.stderrText.find(compilerLine + cCompilerLine), std::string::npos) << result.stderrText;
    const std::string database = readFile("build/debug/compile_commands.json");
    EXPECT_NE(database.find(std::string{ "[\"" } + SCRAP_TEST_CC + "\", \"-std=c17\""), std::string::npos) << database;
    EXPECT_NE(database.find(std::string{ "[\"" } + SCRAP_TEST_CXX + "\", \"-std=c++23\""), std::string::npos) << database;
}

/**
 * A project of C sources alone builds with the entry point it declares, and
 * the standard package.c-std states.
 */
TEST_F(CliE2ETest, RunBuildsAProjectOfCSourcesAlone)
{
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\nc-std = \"11\"\n\n[[bin]]\nname = \"app\"\nsrc = \"src/main.c\"\n");
    writeFile("src/main.c", "#include <stdio.h>\nint main(void) { printf(\"%ld\\n\", __STDC_VERSION__); return 0; }\n");

    auto result = runScrap({ "run" }, { realCompiler(), realCCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stdoutText, "201112\n");
}

/**
 * compile-flags reach the C and the C++ sources, c-compile-flags the C
 * sources alone and cpp-compile-flags the C++ sources alone, in the build
 * and in compile_commands.json alike. Each source stops the build if it is
 * given a flag of the other language or misses its own.
 */
TEST_F(CliE2ETest, BuildPassesTheCompileFlagsOfEachLanguageToItsSources)
{
    writeFile("scrap.toml",
              "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n"
              "compile-flags = [\"-DBOTH\"]\nc-compile-flags = [\"-DONLY_C\"]\ncpp-compile-flags = [\"-DONLY_CPP\"]\n");
    writeFile("src/helper.c", "#if !defined(BOTH) || !defined(ONLY_C) || defined(ONLY_CPP)\n#error wrong flags\n#endif\nint helper(void) { return 0; }\n");
    writeFile("src/main.cpp",
              "#if !defined(BOTH) || !defined(ONLY_CPP) || defined(ONLY_C)\n#error wrong flags\n#endif\nextern \"C\" int helper(void);\nint main() { return helper(); }\n");

    auto result = runScrap({ "build" }, { realCompiler(), realCCompiler() }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string database = readFile("build/debug/compile_commands.json");
    EXPECT_NE(database.find("\"-DBOTH\", \"-DONLY_C\""), std::string::npos) << database;
    EXPECT_NE(database.find("\"-DBOTH\", \"-DONLY_CPP\""), std::string::npos) << database;
    EXPECT_EQ(database.find("\"-DONLY_C\""), database.rfind("\"-DONLY_C\"")) << database;
    EXPECT_EQ(database.find("\"-DONLY_CPP\""), database.rfind("\"-DONLY_CPP\"")) << database;
}

/**
 * A project of C++ sources alone looks for no C compiler, so a CC that
 * cannot be run does not stop it and no line names one.
 */
TEST_F(CliE2ETest, BuildOfCxxSourcesAloneLooksForNoCCompiler)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "build" }, { realCompiler(), "CC=absent-cc" }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("C compiler"), std::string::npos) << result.stderrText;
}

/**
 * A CC that cannot be run is reported rather than passed over for cc, and
 * nothing is built.
 */
TEST_F(CliE2ETest, BuildReportsACCompilerThatCannotBeRun)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/helper.c", "int helper(void) { return 0; }\n");

    auto result = runScrap({ "build" }, { realCompiler(), "CC=absent-cc" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: CC names 'absent-cc', which cannot be run\n"
                                     "hint: set CC to the path of a compiler, or unset it to search for one\n"),
              std::string::npos)
        << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

/**
 * Without CC, and with no C compiler on PATH, a build with C sources says
 * how to provide one.
 */
TEST_F(CliE2ETest, BuildReportsNoCCompilerFound)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/helper.c", "int helper(void) { return 0; }\n");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "build" }, { realCompiler(), "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: no C compiler found\n"
                                     "hint: install a C compiler, or set CC to the one to use\n"),
              std::string::npos)
        << result.stderrText;
}

/**
 * With nothing chosen and no C compiler on the system, an installed
 * toolchain is not used in its place, and a build with C sources says how to
 * select one that can build C, as a build without a C++ compiler does.
 */
TEST_F(CliE2ETest, BuildWithCSourcesDoesNotChooseAnInstalledToolchainUnasked)
{
    installWorkingToolchain("clang", "20.1.0");
    installWorkingToolchain("gcc", "15.2.0");
    recordWorkingCCompiler("gcc", "15.2.0", "-DTOOLCHAIN_C");
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/helper.c", "int helper(void) { return 0; }\n");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "build" }, { realCompiler(), "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: no C compiler found\n"
                                     "hint: select an installed toolchain with 'scrap toolchain select <toolchain>', such as 'gcc@15.2.0'\n"),
              std::string::npos)
        << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "build"));
}

/**
 * An installed toolchain that records no C compiler is not shown as one to
 * select for a build with C sources, since selecting it would not build them.
 */
TEST_F(CliE2ETest, BuildWithCSourcesDoesNotSuggestAToolchainThatRecordsNoCCompiler)
{
    installWorkingToolchain("gcc", "15.2.0");
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/helper.c", "int helper(void) { return 0; }\n");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "build" }, { realCompiler(), "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: no C compiler found\n"
                                     "hint: install a C compiler, or set CC to the one to use\n"),
              std::string::npos)
        << result.stderrText;
}

/**
 * A C standard the C compiler cannot build is reported after a C++ standard
 * the C++ compiler cannot build, so both are known at once.
 */
TEST_F(CliE2ETest, BuildReportsTheCAndCxxStandardsTheCompilersCannotBuild)
{
    // The compilers answer as gcc 13, which has no C++26, and gcc 8, which has
    // no C23.
    writeFile("scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\nstd = \"26\"\nc-std = \"23\"\n");
    writeFile("src/main.cpp", MainSource);
    writeFile("src/helper.c", "int helper(void) { return 0; }\n");
    makeDummy("gcc13-c++",
              "case \"$*\" in *-dM*) printf '#define __GNUC__ 13\\n#define __GNUC_MINOR__ 3\\n';; esac\n"
              "exit 0");
    makeDummy("gcc8-cc",
              "case \"$*\" in *-dM*) printf '#define __GNUC__ 8\\n#define __GNUC_MINOR__ 5\\n';; esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "gcc13-c++").string();
    const std::string cCompiler = (std::filesystem::canonical(_root) / "bin" / "gcc8-cc").string();

    auto result = runScrap({ "build" }, { "CXX=" + compiler, "CC=" + cCompiler }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    const std::string cxxReport = "error: '" + compiler + "' does not support C++26\nhint: use a newer compiler, or set std in scrap.toml to an older standard\n";
    const std::string cReport = "error: '" + cCompiler + "' does not support C23\nhint: use a newer compiler, or set c-std in scrap.toml to an older standard\n";
    EXPECT_NE(result.stderrText.find(cxxReport + cReport), std::string::npos) << result.stderrText;
    EXPECT_NE(readFile("build/debug/compile_commands.json").find("\"-std=c23\""), std::string::npos);
}

/**
 * An installed toolchain compiles C sources with the C compiler its record
 * names, never CC, and gives it none of the compile arguments that choose a
 * C++ library.
 */
TEST_F(CliE2ETest, BuildCompilesCSourcesWithTheCCompilerTheToolchainRecords)
{
    installWorkingToolchain("gcc", "15.2.0");
    recordWorkingCCompiler("gcc", "15.2.0", "-DCHOSEN_FOR_CXX");
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/answer.c", "int answer(void) { int new = 0; return new; }\n");
    writeFile("src/main.cpp", "extern \"C\" int answer(void);\nint main() { return answer(); }\n");

    auto result = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=gcc@15.2.0", "CC=absent-cc" }, _root, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("C compiler"), std::string::npos) << result.stderrText;
    const std::string cCompiler = (_root / "toolchains" / "gcc" / "15.2.0" / hostDirectoryName() / "bin" / "gcc").string();
    const std::string database = readFile("build/debug/compile_commands.json");
    EXPECT_NE(database.find("[\"" + cCompiler + "\", \"-std=c17\""), std::string::npos) << database;
    const auto chosen = database.find("\"-DCHOSEN_FOR_CXX\"");
    ASSERT_NE(chosen, std::string::npos) << database;
    EXPECT_EQ(database.find("\"-DCHOSEN_FOR_CXX\"", chosen + 1), std::string::npos) << database;
}

/**
 * A toolchain installed by an earlier scrap records no C compiler: it still
 * builds C++, and a build with C sources says the record names none, with
 * how to install it again or use the compilers of the system.
 */
TEST_F(CliE2ETest, BuildAsksToInstallAgainAToolchainThatRecordsNoCCompiler)
{
    installWorkingToolchain("gcc", "15.2.0");
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    auto cxx = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=gcc@15.2.0" }, _root, BuildTimeout);
    ASSERT_EQ(cxx.exitCode, 0) << cxx.stderrText;

    writeFile("src/helper.c", "int helper(void) { return 0; }\n");
    auto result = runScrap({ "build" }, { "SCRAP_TOOLCHAIN=gcc@15.2.0" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    const std::string record = (_root / "toolchains" / "gcc" / "15.2.0" / hostDirectoryName() / ".scrap-toolchain.toml").string();
    const std::string hint = "hint: run 'scrap toolchain install --force gcc@15.2.0' if an earlier scrap installed it, or set SCRAP_TOOLCHAIN to system to use the compilers found on the system\n";
    EXPECT_EQ(result.stderrText, "error: cannot use the installed toolchain: '" + record + "' names no C compiler\n" + hint);
}

namespace {

/**
 * A clang-format that answers --version as 18.1.3, records each command line
 * in "format-calls" next to bin/, and formats the file it is given last into
 * "formatted": over the file with -i, on standard output without. A file
 * whose name holds "bad" makes it fail with what an unknown style makes
 * clang-format say.
 */
std::string stubClangFormat(const std::filesystem::path& root)
{
    return "case \"$1\" in --version) echo 'stub clang-format version 18.1.3'; exit 0;; esac\n"
           "printf '%s\\n' \"$*\" >> '"
           + (root / "format-calls").string()
           + "'\n"
             "for file; do :; done\n"
             "case \"$file\" in *bad*) echo 'Invalid value for -style' >&2; exit 1;; esac\n"
             "case \"$1\" in -i) printf 'formatted\\n' > \"$file\";; *) printf 'formatted\\n';; esac\n";
}

/// A source no clang-format leaves as it is.
constexpr std::string_view UnformattedSource = "int main(){int a=1;int b=2;return a+b;}\n";

/**
 * The directory of the program @p name on the PATH this test runs with, or
 * nothing when there is none.
 */
std::optional<std::filesystem::path> toolDirectory(const std::string_view name)
{
    const char* const path = std::getenv("PATH");
    if (path == nullptr) {
        return std::nullopt;
    }
    std::string_view rest{ path };
    while (! rest.empty()) {
        const std::size_t end = rest.find(':');
        const std::filesystem::path directory{ rest.substr(0, end) };
        if ((! directory.empty()) && (::access((directory / name).c_str(), X_OK) == 0)) {
            return directory;
        }
        rest = (end == std::string_view::npos) ? std::string_view{} : rest.substr(end + 1);
    }
    return std::nullopt;
}

/**
 * The major version in what `--version` of an LLVM tool prints, such as 22
 * for "Homebrew clang-format version 22.1.8", or 0 when there is none.
 */
int majorToolVersion(const std::string_view versionText)
{
    constexpr std::string_view Marker = "version ";
    const std::size_t start = versionText.find(Marker);
    if (start == std::string_view::npos) {
        return 0;
    }
    int major = 0;
    for (const char c : versionText.substr(start + Marker.size())) {
        if ((c < '0') || (c > '9')) {
            break;
        }
        major = (major * 10) + (c - '0');
    }
    return major;
}

}  // namespace

/**
 * The sources and headers a build uses are formatted and a file outside
 * them is not, with the clang-format used named first.
 */
TEST_F(CliE2ETest, FormatFormatsTheFilesOfTheProject)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", UnformattedSource);
    writeFile("include/app.h", UnformattedSource);
    writeFile("tools/gen.cpp", UnformattedSource);

    auto result = runScrap({ "format" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    const std::string program = (_root / "bin" / "clang-format").string();
    EXPECT_EQ(result.stderrText, "Using clang-format '" + program + "' (version 18.1.3)\n");
    EXPECT_EQ(readFile("src/main.cpp"), "formatted\n");
    EXPECT_EQ(readFile("include/app.h"), "formatted\n");
    EXPECT_EQ(readFile("tools/gen.cpp"), UnformattedSource);
    EXPECT_EQ(readFile("format-calls"), "-i include/app.h\n-i src/main.cpp\n");
}

/**
 * A named file is formatted alone, a named directory with what lies below
 * it, and a named file the format does not cover is left out with a warning.
 */
TEST_F(CliE2ETest, FormatFormatsOnlyTheNamedFilesAndDirectories)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", ValidManifest);
    for (const char* file : { "src/a.cpp", "src/net/b.cpp", "src/net/c.cpp", "tools/gen.cpp" }) {
        writeFile(file, UnformattedSource);
    }
    const std::string path = "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin";

    auto file = runScrap({ "format", "src/a.cpp" }, { path }, _root);
    ASSERT_EQ(file.exitCode, 0) << file.stderrText;
    EXPECT_EQ(readFile("src/a.cpp"), "formatted\n");
    EXPECT_EQ(readFile("src/net/b.cpp"), UnformattedSource);

    auto directory = runScrap({ "format", "net" }, { path }, _root / "src");
    ASSERT_EQ(directory.exitCode, 0) << directory.stderrText;
    EXPECT_EQ(readFile("src/net/b.cpp"), "formatted\n");
    EXPECT_EQ(readFile("src/net/c.cpp"), "formatted\n");

    auto outside = runScrap({ "format", "tools/gen.cpp" }, { path }, _root);
    ASSERT_TRUE(outside.exitedNormally);
    EXPECT_EQ(outside.exitCode, 0);
    EXPECT_EQ(outside.stderrText, "warning: leaving out 'tools/gen.cpp', which scrap format does not cover\n");
    EXPECT_EQ(readFile("tools/gen.cpp"), UnformattedSource);

    auto emptyDirectory = runScrap({ "format", "tools" }, { path }, _root);
    ASSERT_TRUE(emptyDirectory.exitedNormally);
    EXPECT_EQ(emptyDirectory.exitCode, 0);
    EXPECT_EQ(emptyDirectory.stderrText, "warning: leaving out 'tools', which holds nothing scrap format covers\n");
    EXPECT_EQ(readFile("format-calls"), "-i src/a.cpp\n-i src/net/b.cpp\n-i src/net/c.cpp\n");
}

TEST_F(CliE2ETest, FormatReportsAPathThatNamesNothing)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", UnformattedSource);

    auto result = runScrap({ "format", "src/main.cpp", "src/nope.cpp" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: 'src/nope.cpp' does not exist\n"
              "hint: pass a file or directory inside the project, or omit the path to format the whole project\n");
    EXPECT_EQ(readFile("src/main.cpp"), UnformattedSource);
}

TEST_F(CliE2ETest, FormatPassesTheStyleOfTheManifest)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", std::string{ ValidManifest } + "\n[format]\nstyle = \"{BasedOnStyle: llvm, IndentWidth: 4}\"\n");
    writeFile("src/main.cpp", UnformattedSource);

    auto result = runScrap({ "format" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" }, _root);

    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(readFile("format-calls"), "-i --style={BasedOnStyle: llvm, IndentWidth: 4} src/main.cpp\n");
}

TEST_F(CliE2ETest, FormatRejectsAKeyTheFormatTableDoesNotHold)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", std::string{ ValidManifest } + "\n[format]\nindent = 4\n");
    writeFile("src/main.cpp", UnformattedSource);

    auto result = runScrap({ "format" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: format.indent: unknown key; expected one of tool style\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(readFile("src/main.cpp"), UnformattedSource);
}

TEST_F(CliE2ETest, FormatReportsAMissingClangFormat)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", UnformattedSource);
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "format" }, { "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              "error: clang-format not found in PATH\n"
              "hint: install clang-format and make sure it is on PATH\n");
    EXPECT_EQ(readFile("src/main.cpp"), UnformattedSource);
}

/**
 * A file clang-format fails on is reported with what clang-format wrote, and
 * the files after it are still formatted.
 */
TEST_F(CliE2ETest, FormatReportsWhatAFailingClangFormatWroteAndGoesOn)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/bad.cpp", UnformattedSource);
    writeFile("src/main.cpp", UnformattedSource);

    auto result = runScrap({ "format" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("\nerror: failed to format 'src/bad.cpp'\nInvalid value for -style\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(readFile("src/bad.cpp"), UnformattedSource);
    EXPECT_EQ(readFile("src/main.cpp"), "formatted\n");
}

/**
 * Without a style in the manifest, a real clang-format follows the
 * .clang-format of the project.
 */
TEST_F(CliE2ETest, FormatWithARealClangFormatFollowsItsConfigurationFile)
{
    const auto directory = toolDirectory("clang-format");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-format on PATH";
    }
    writeFile("scrap.toml", ValidManifest);
    writeFile(".clang-format", "IndentWidth: 8\n");
    writeFile("src/main.cpp", UnformattedSource);

    auto result = runScrap({ "format" }, { "PATH=" + directory->string() + ":/usr/bin:/bin" }, _root, RealToolTimeout);

    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(readFile("src/main.cpp"), "int main() {\n        int a = 1;\n        int b = 2;\n        return a + b;\n}\n");
}

/**
 * The style in the manifest takes the place of the .clang-format.
 */
TEST_F(CliE2ETest, FormatWithARealClangFormatFollowsTheStyleOfTheManifest)
{
    const auto directory = toolDirectory("clang-format");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-format on PATH";
    }
    writeFile("scrap.toml", std::string{ ValidManifest } + "\n[format]\nstyle = \"llvm\"\n");
    writeFile(".clang-format", "IndentWidth: 8\n");
    writeFile("src/main.cpp", UnformattedSource);

    auto result = runScrap({ "format" }, { "PATH=" + directory->string() + ":/usr/bin:/bin" }, _root, RealToolTimeout);

    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(readFile("src/main.cpp"), "int main() {\n  int a = 1;\n  int b = 2;\n  return a + b;\n}\n");
}

TEST_F(CliE2ETest, FormatWithARealClangFormatReportsAStyleItRejects)
{
    const auto directory = toolDirectory("clang-format");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-format on PATH";
    }
    writeFile("scrap.toml", std::string{ ValidManifest } + "\n[format]\nstyle = \"no-such-style\"\n");
    writeFile("src/main.cpp", UnformattedSource);

    auto result = runScrap({ "format" }, { "PATH=" + directory->string() + ":/usr/bin:/bin" }, _root, RealToolTimeout);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("\nerror: failed to format 'src/main.cpp'\n"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("-style"), std::string::npos) << result.stderrText;
    EXPECT_EQ(readFile("src/main.cpp"), UnformattedSource);
}

/**
 * A clang-format that cannot be started would fail every file the same way,
 * so the format stops at the first.
 */
TEST_F(CliE2ETest, FormatStopsAtAClangFormatThatCannotBeStarted)
{
    makeDummy("clang-format", "rm -f \"$0\"\necho 'clang-format version 18.1.3'\n");
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/a.cpp", UnformattedSource);
    writeFile("src/b.cpp", UnformattedSource);

    auto result = runScrap({ "format" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    const std::string program = (_root / "bin" / "clang-format").string();
    const std::string cannotRun = "error: cannot run '" + program + "': ";
    const auto first = result.stderrText.find(cannotRun);
    ASSERT_NE(first, std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find(cannotRun, first + 1), std::string::npos) << result.stderrText;
}

/**
 * A check changes no file, reports each file formatting would change and
 * fails; once the files are formatted, it passes.
 */
TEST_F(CliE2ETest, FormatCheckReportsWhatFormattingWouldChange)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("include/app.h", "formatted\n");
    writeFile("src/main.cpp", UnformattedSource);
    const std::string path = "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin";

    auto before = runScrap({ "format", "--check" }, { path }, _root);
    ASSERT_TRUE(before.exitedNormally);
    EXPECT_EQ(before.exitCode, 1);
    const std::string program = (_root / "bin" / "clang-format").string();
    EXPECT_EQ(before.stderrText,
              "Using clang-format '" + program + "' (version 18.1.3)\n"
                                                 "warning: 'src/main.cpp' is not formatted\n"
                                                 "hint: run the same command without --check to format the files\n");
    EXPECT_EQ(readFile("src/main.cpp"), UnformattedSource);
    EXPECT_EQ(readFile("format-calls"), "include/app.h\nsrc/main.cpp\n");

    ASSERT_EQ(runScrap({ "format" }, { path }, _root).exitCode, 0);
    auto after = runScrap({ "format", "--check" }, { path }, _root);
    ASSERT_TRUE(after.exitedNormally);
    EXPECT_EQ(after.exitCode, 0);
    EXPECT_EQ(after.stderrText, "Using clang-format '" + program + "' (version 18.1.3)\n");
}

/**
 * A file a check fails on is reported with what clang-format wrote, and the
 * files after it are still checked.
 */
TEST_F(CliE2ETest, FormatCheckReportsWhatAFailingClangFormatWroteAndGoesOn)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/bad.cpp", UnformattedSource);
    writeFile("src/main.cpp", UnformattedSource);

    auto result = runScrap({ "format", "--check" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("\nerror: failed to check 'src/bad.cpp'\nInvalid value for -style\nwarning: 'src/main.cpp' is not formatted\n"), std::string::npos)
        << result.stderrText;
    EXPECT_EQ(readFile("src/bad.cpp"), UnformattedSource);
    EXPECT_EQ(readFile("src/main.cpp"), UnformattedSource);
}

/**
 * A real clang-format finds the file it would change, and none once the
 * project is formatted.
 */
TEST_F(CliE2ETest, FormatCheckWithARealClangFormatPassesOnceFormatted)
{
    const auto directory = toolDirectory("clang-format");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-format on PATH";
    }
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", UnformattedSource);
    const std::string path = "PATH=" + directory->string() + ":/usr/bin:/bin";

    auto before = runScrap({ "format", "--check" }, { path }, _root, RealToolTimeout);
    ASSERT_TRUE(before.exitedNormally);
    EXPECT_EQ(before.exitCode, 1);
    EXPECT_NE(before.stderrText.find("warning: 'src/main.cpp' is not formatted\n"), std::string::npos) << before.stderrText;
    EXPECT_EQ(readFile("src/main.cpp"), UnformattedSource);

    ASSERT_EQ(runScrap({ "format" }, { path }, _root, RealToolTimeout).exitCode, 0);
    auto after = runScrap({ "format", "--check" }, { path }, _root, RealToolTimeout);
    EXPECT_EQ(after.exitCode, 0) << after.stderrText;
}

/**
 * A project fresh from scrap new is formatted as its .clang-format asks.
 */
TEST_F(CliE2ETest, NewProjectPassesFormatCheckWithARealClangFormat)
{
    const auto directory = toolDirectory("clang-format");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-format on PATH";
    }
    const std::string path = "PATH=" + directory->string() + ":/usr/bin:/bin";
    const auto version = runProgram({ (*directory / "clang-format").string(), "--version" }, { path }, _root, RealToolTimeout);
    if (majorToolVersion(version.stdoutText) < 16) {
        GTEST_SKIP() << "the .clang-format of the template needs clang-format 16 or later: " << version.stdoutText;
    }
    std::filesystem::create_directories(_root / "work");
    ASSERT_EQ(runScrap({ "new", "hello" }, {}, _root / "work").exitCode, 0);

    auto result = runScrap({ "format", "--check" }, { path }, _root / "work" / "hello", RealToolTimeout);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
}

TEST_F(CliE2ETest, FormatCheckStopsAtAClangFormatThatCannotBeStarted)
{
    makeDummy("clang-format", "rm -f \"$0\"\necho 'clang-format version 18.1.3'\n");
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/a.cpp", UnformattedSource);
    writeFile("src/b.cpp", UnformattedSource);

    auto result = runScrap({ "format", "--check" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    const std::string cannotRun = "error: cannot run '" + (_root / "bin" / "clang-format").string() + "': ";
    const auto first = result.stderrText.find(cannotRun);
    ASSERT_NE(first, std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find(cannotRun, first + 1), std::string::npos) << result.stderrText;
}

namespace {

/**
 * A clang-tidy that answers --version as 18.1.3, records each command line
 * in "check-calls" next to bin/, and writes a warning for the file it is
 * given last. A file whose name holds "bad" makes it write an error and
 * exit with 1, as a diagnostic it judges an error does.
 */
std::string stubClangTidy(const std::filesystem::path& root)
{
    return "case \"$1\" in --version) echo 'LLVM version 18.1.3'; exit 0;; esac\n"
           "printf '%s\\n' \"$*\" >> '"
           + (root / "check-calls").string()
           + "'\n"
             "for file; do :; done\n"
             "case \"$file\" in *bad*) echo \"$file:1:1: error: bad [stub]\"; exit 1;; esac\n"
             "echo \"$file:1:1: warning: checked [stub]\"\n";
}

/// A source that uses 0 as a null pointer.
constexpr std::string_view NullAsZeroSource = "int main() { int* p = 0; return p == nullptr ? 0 : 1; }\n";

/// The configuration that enables modernize-use-nullptr alone.
constexpr std::string_view NullptrCheckConfiguration = "Checks: '-*,modernize-use-nullptr'\n";

}  // namespace

/**
 * Each source of the project is analyzed with the commands a build would
 * compile it with, written to the database first, and nothing is compiled.
 */
TEST_F(CliE2ETest, CheckAnalyzesTheSourcesOfTheProject)
{
    makeDummy("clang-tidy", stubClangTidy(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/util.cpp", MainSource);
    writeFile("include/app.h", MainSource);

    auto result = runScrap({ "check", "-j", "1" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(result.stdoutText.empty()) << result.stdoutText;
    const std::string program = (_root / "bin" / "clang-tidy").string();
    EXPECT_EQ(result.stderrText,
              std::string{ "Using the system compiler '" } + SCRAP_TEST_CXX + "' (from CXX)\n"
                  + "Using clang-tidy '" + program + "' (version 18.1.3)\n"
                  + "    Checking src/main.cpp\n"
                    "src/main.cpp:1:1: warning: checked [stub]\n"
                    "    Checking src/util.cpp\n"
                    "src/util.cpp:1:1: warning: checked [stub]\n"
                    "    Finished debug check\n");
    EXPECT_EQ(readFile("check-calls"), "--quiet -p=build/debug src/main.cpp\n--quiet -p=build/debug src/util.cpp\n");
    EXPECT_NE(readFile("build/debug/compile_commands.json").find("\"file\": \"src/util.cpp\""), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "obj"));
}

/**
 * A named source is analyzed alone, and a named header is left out with a
 * warning, before clang-tidy is looked for.
 */
TEST_F(CliE2ETest, CheckAnalyzesOnlyTheNamedSources)
{
    makeDummy("clang-tidy", stubClangTidy(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/util.cpp", MainSource);
    writeFile("include/a.hpp", MainSource);
    const std::vector<std::string> environment{ "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() };

    auto source = runScrap({ "check", "src/main.cpp" }, environment, _root);
    ASSERT_EQ(source.exitCode, 0) << source.stderrText;
    EXPECT_NE(source.stderrText.find("src/main.cpp:1:1: warning: checked [stub]\n"), std::string::npos) << source.stderrText;
    EXPECT_EQ(source.stderrText.find("src/util.cpp"), std::string::npos) << source.stderrText;

    auto header = runScrap({ "check", "include/a.hpp" }, environment, _root);
    ASSERT_TRUE(header.exitedNormally);
    EXPECT_EQ(header.exitCode, 0);
    EXPECT_EQ(header.stderrText,
              std::string{ "Using the system compiler '" } + SCRAP_TEST_CXX + "' (from CXX)\n"
                  + "warning: leaving out 'include/a.hpp', which scrap check does not cover\n");
    EXPECT_EQ(readFile("check-calls"), "--quiet -p=build/debug src/main.cpp\n");
}

/**
 * The checks of the manifest take the place of those of .clang-tidy.
 */
TEST_F(CliE2ETest, CheckPassesTheChecksOfTheManifest)
{
    makeDummy("clang-tidy", stubClangTidy(_root));
    writeFile("scrap.toml", std::string{ ValidManifest } + "\n[check]\nchecks = \"readability-braces-around-statements\"\n");
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "check" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() }, _root);

    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(readFile("check-calls"), "--quiet -p=build/debug --checks=-*,readability-braces-around-statements src/main.cpp\n");
}

/**
 * With --release, the commands of the release profile are written and
 * analyzed with.
 */
TEST_F(CliE2ETest, CheckUsesTheCommandsOfTheReleaseProfile)
{
    makeDummy("clang-tidy", stubClangTidy(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "check", "--release" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() }, _root);

    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(result.stderrText.ends_with("    Finished release check\n")) << result.stderrText;
    EXPECT_EQ(readFile("check-calls"), "--quiet -p=build/release src/main.cpp\n");
    EXPECT_TRUE(std::filesystem::exists(_root / "build" / "release" / "compile_commands.json"));
}

TEST_F(CliE2ETest, CheckReportsAMissingClangTidy)
{
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "check" }, { "PATH=" + (_root / "empty").string(), realCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText,
              std::string{ "Using the system compiler '" } + SCRAP_TEST_CXX + "' (from CXX)\n"
                  + "error: clang-tidy not found in PATH\n"
                    "hint: install clang-tidy and make sure it is on PATH\n");
}

/**
 * The files clang-tidy failed on are named after what it wrote, every file
 * is still analyzed, and the check fails.
 */
TEST_F(CliE2ETest, CheckReportsTheFilesClangTidyFailedOn)
{
    makeDummy("clang-tidy", stubClangTidy(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/bad.cpp", MainSource);
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "check", "-j", "1" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stderrText.ends_with("    Checking src/bad.cpp\n"
                                            "src/bad.cpp:1:1: error: bad [stub]\n"
                                            "    Checking src/main.cpp\n"
                                            "src/main.cpp:1:1: warning: checked [stub]\n"
                                            "error: failed to check 'src/bad.cpp'\n"
                                            "hint: fix the errors reported above and run the command again\n"))
        << result.stderrText;
}

/**
 * A clang-tidy that enables no check, as clang-tidy 22 and later do without a
 * configuration, is asked about the file it failed on, and how to enable
 * checks follows the hint to fix the errors.
 */
TEST_F(CliE2ETest, CheckSaysHowToEnableChecksWhenClangTidyEnablesNone)
{
    makeDummy("clang-tidy",
              "case \"$1\" in --version) echo 'LLVM version 22.1.8'; exit 0;; --list-checks) echo 'No checks enabled.'; exit 1;; esac\n"
              "echo 'Error: no checks enabled.'\n"
              "exit 1\n");
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "check" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stderrText.ends_with("error: failed to check 'src/main.cpp'\n"
                                            "hint: fix the errors reported above and run the command again\n"
                                            "hint: enable checks in a .clang-tidy, or with 'checks' in the [check] table of scrap.toml\n"))
        << result.stderrText;
}

/**
 * With checks in the manifest, clang-tidy always enables some, so a failure
 * asks it nothing more.
 */
TEST_F(CliE2ETest, CheckAsksNothingMoreWhenTheManifestNamesChecks)
{
    makeDummy("clang-tidy", stubClangTidy(_root));
    writeFile("scrap.toml", std::string{ ValidManifest } + "\n[check]\nchecks = \"readability-*\"\n");
    writeFile("src/bad.cpp", MainSource);
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "check", "-j", "1" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(readFile("check-calls"),
              "--quiet -p=build/debug --checks=-*,readability-* src/bad.cpp\n"
              "--quiet -p=build/debug --checks=-*,readability-* src/main.cpp\n");
    EXPECT_EQ(result.stderrText.find("hint: enable checks"), std::string::npos) << result.stderrText;
}

/**
 * A clang-tidy that cannot be started would fail every file the same way,
 * so the check stops at the first.
 */
TEST_F(CliE2ETest, CheckStopsAtAClangTidyThatCannotBeStarted)
{
    makeDummy("clang-tidy", "rm -f \"$0\"\necho 'LLVM version 18.1.3'\n");
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/a.cpp", MainSource);
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "check", "-j", "1" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stderrText.ends_with("    Checking src/a.cpp\n"
                                            "error: cannot run '"
                                            + (_root / "bin" / "clang-tidy").string() + "': " + std::make_error_code(std::errc::no_such_file_or_directory).message() + "\n"))
        << result.stderrText;
}

/**
 * A project that states it builds nothing has nothing to analyze: its
 * database is emptied, as a build empties it, and neither a compiler nor
 * clang-tidy is looked for.
 */
TEST_F(CliE2ETest, CheckEmptiesTheDatabaseOfAProjectThatBuildsNothing)
{
    writeFile("scrap.toml", ManifestWithoutTargets);
    writeFile("build/debug/compile_commands.json", "stale");
    std::filesystem::create_directories(_root / "empty");

    auto result = runScrap({ "check" }, { "PATH=" + (_root / "empty").string() }, _root);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(result.stderrText.empty()) << result.stderrText;
    EXPECT_EQ(readFile("build/debug/compile_commands.json").find("stale"), std::string::npos);
}

/**
 * A real clang-tidy analyzes the project without a build, following its
 * .clang-tidy, and a warning alone does not fail the check.
 */
TEST_F(CliE2ETest, CheckWithARealClangTidyFollowsItsConfigurationFile)
{
    const auto directory = toolDirectory("clang-tidy");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-tidy on PATH";
    }
    writeFile("scrap.toml", ValidManifest);
    writeFile(".clang-tidy", NullptrCheckConfiguration);
    writeFile("src/main.cpp", NullAsZeroSource);

    auto result = runScrap({ "check" }, { "PATH=" + directory->string() + ":/usr/bin:/bin", realCompiler() }, _root, RealToolTimeout);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Using clang-tidy '" + (*directory / "clang-tidy").string() + "' (version "), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("src/main.cpp:1:23: warning: use nullptr [modernize-use-nullptr]"), std::string::npos) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "build" / "debug" / "obj"));
}

/**
 * A warning .clang-tidy makes an error fails the check.
 */
TEST_F(CliE2ETest, CheckWithARealClangTidyFailsOnAWarningMadeAnError)
{
    const auto directory = toolDirectory("clang-tidy");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-tidy on PATH";
    }
    writeFile("scrap.toml", ValidManifest);
    writeFile(".clang-tidy", std::string{ NullptrCheckConfiguration } + "WarningsAsErrors: 'modernize-use-nullptr'\n");
    writeFile("src/main.cpp", NullAsZeroSource);

    auto result = runScrap({ "check" }, { "PATH=" + directory->string() + ":/usr/bin:/bin", realCompiler() }, _root, RealToolTimeout);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("\nerror: failed to check 'src/main.cpp'\n"), std::string::npos) << result.stderrText;
}

/**
 * The checks of the manifest take the place of those of .clang-tidy.
 */
TEST_F(CliE2ETest, CheckWithARealClangTidyFollowsTheChecksOfTheManifest)
{
    const auto directory = toolDirectory("clang-tidy");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-tidy on PATH";
    }
    writeFile("scrap.toml", std::string{ ValidManifest } + "\n[check]\nchecks = \"readability-braces-around-statements\"\n");
    writeFile(".clang-tidy", NullptrCheckConfiguration);
    writeFile("src/main.cpp", "int main() { int* p = 0; if (p) return 1; return 0; }\n");

    auto result = runScrap({ "check" }, { "PATH=" + directory->string() + ":/usr/bin:/bin", realCompiler() }, _root, RealToolTimeout);

    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("[readability-braces-around-statements]"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("[modernize-use-nullptr]"), std::string::npos) << result.stderrText;
}

/**
 * The commands of the release profile define NDEBUG, so what only they
 * compile is analyzed with --release alone.
 */
TEST_F(CliE2ETest, CheckWithARealClangTidyAnalyzesWithTheCommandsOfTheProfile)
{
    const auto directory = toolDirectory("clang-tidy");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-tidy on PATH";
    }
    writeFile("scrap.toml", ValidManifest);
    writeFile(".clang-tidy", NullptrCheckConfiguration);
    writeFile("src/main.cpp", "#ifdef NDEBUG\nint* released = 0;\n#endif\nint main() { return 0; }\n");
    const std::vector<std::string> environment{ "PATH=" + directory->string() + ":/usr/bin:/bin", realCompiler() };

    auto debug = runScrap({ "check" }, environment, _root, RealToolTimeout);
    ASSERT_EQ(debug.exitCode, 0) << debug.stderrText;
    EXPECT_EQ(debug.stderrText.find("[modernize-use-nullptr]"), std::string::npos) << debug.stderrText;

    auto release = runScrap({ "check", "--release", "-j", "1" }, environment, _root, RealToolTimeout);
    ASSERT_EQ(release.exitCode, 0) << release.stderrText;
    EXPECT_NE(release.stderrText.find("src/main.cpp:2:17: warning: use nullptr [modernize-use-nullptr]"), std::string::npos) << release.stderrText;
}

/**
 * A source two targets compile is analyzed once, with the command of each.
 */
TEST_F(CliE2ETest, CheckWithARealClangTidyAnalyzesASharedSourceWithTheCommandOfEachTarget)
{
    const auto directory = toolDirectory("clang-tidy");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-tidy on PATH";
    }
    writeFile("scrap.toml",
              "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n"
              "[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\ndefines = [\"IN_APP\"]\n\n"
              "[[bin]]\nname = \"tool\"\nsrc = \"src/tool.cpp\"\ndefines = [\"IN_TOOL\"]\n");
    writeFile(".clang-tidy", NullptrCheckConfiguration);
    writeFile("src/main.cpp", MainSource);
    writeFile("src/tool.cpp", MainSource);
    writeFile("src/shared.cpp", "#ifdef IN_APP\nint* inApp = 0;\n#endif\n#ifdef IN_TOOL\nint* inTool = 0;\n#endif\n");

    auto result = runScrap({ "check", "src/shared.cpp" }, { "PATH=" + directory->string() + ":/usr/bin:/bin", realCompiler() }, _root, RealToolTimeout);

    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string checking = "    Checking src/shared.cpp\n";
    const auto first = result.stderrText.find(checking);
    ASSERT_NE(first, std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find(checking, first + 1), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("src/shared.cpp:2:14: warning: use nullptr [modernize-use-nullptr]"), std::string::npos) << result.stderrText;
    EXPECT_NE(result.stderrText.find("src/shared.cpp:5:15: warning: use nullptr [modernize-use-nullptr]"), std::string::npos) << result.stderrText;
}

/**
 * A project fresh from scrap new is analyzed with the checks of its
 * .clang-tidy, which clang-tidy 22 and later need, as they enable none
 * without a configuration. A null dereference shows a check of it ran, and
 * a warning alone passes.
 */
TEST_F(CliE2ETest, NewProjectPassesCheckWithARealClangTidy)
{
    const auto directory = toolDirectory("clang-tidy");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-tidy on PATH";
    }
    std::filesystem::create_directories(_root / "work");
    ASSERT_EQ(runScrap({ "new", "hello" }, {}, _root / "work").exitCode, 0);
    writeFile("work/hello/src/main.cpp", "int main()\n{\n    int* pointer = nullptr;\n    return *pointer;\n}\n");

    auto result = runScrap({ "check" }, { "PATH=" + directory->string() + ":/usr/bin:/bin", realCompiler() }, _root / "work" / "hello", RealToolTimeout);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("[clang-analyzer-core.NullDereference]"), std::string::npos) << result.stderrText;
}

/**
 * A real clang-tidy finds the standard library the compiler of the system
 * compiles against, so the source scrap new writes is analyzed as it is.
 */
TEST_F(CliE2ETest, CheckWithARealClangTidyFindsTheStandardLibrary)
{
    const auto directory = toolDirectory("clang-tidy");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-tidy on PATH";
    }
    std::filesystem::create_directories(_root / "work");
    ASSERT_EQ(runScrap({ "new", "hello" }, {}, _root / "work").exitCode, 0);
    ASSERT_NE(readFile("work/hello/src/main.cpp").find("#include <"), std::string::npos);

    auto result = runScrap({ "check" }, { "PATH=" + directory->string() + ":/usr/bin:/bin", realCompiler() }, _root / "work" / "hello", RealToolTimeout);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
}

/**
 * A real clang-tidy 22 or later enables no check in a project without a
 * configuration, and the check says how to enable some.
 */
TEST_F(CliE2ETest, CheckWithARealClangTidySaysHowToEnableChecksWhenNoneAre)
{
    const auto directory = toolDirectory("clang-tidy");
    if (! directory.has_value()) {
        GTEST_SKIP() << "no clang-tidy on PATH";
    }
    const std::string path = "PATH=" + directory->string() + ":/usr/bin:/bin";
    const auto version = runProgram({ (*directory / "clang-tidy").string(), "--version" }, { path }, _root, RealToolTimeout);
    if (majorToolVersion(version.stdoutText) < 22) {
        GTEST_SKIP() << "clang-tidy before 22 enables its default checks without a configuration: " << version.stdoutText;
    }
    if (underAClangTidyConfiguration(std::filesystem::canonical(_root))) {
        GTEST_SKIP() << "the temp location is under a .clang-tidy";
    }
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);

    auto result = runScrap({ "check" }, { path, realCompiler() }, _root, RealToolTimeout);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.stderrText.ends_with("hint: enable checks in a .clang-tidy, or with 'checks' in the [check] table of scrap.toml\n")) << result.stderrText;
}

// --- the environment a command ran in ------------------------------------------

/**
 * @p record, the text of an environment record, with the value of @p name
 * put to @p value.
 */
[[nodiscard]] static std::string withRecordedValue(const std::string& record, const std::string_view name, const std::string_view value)
{
    std::istringstream lines{ record };
    std::string changed;
    for (std::string line; std::getline(lines, line);) {
        if (line.starts_with(std::string{ name } + " = ")) {
            line = std::string{ name } + " = '" + std::string{ value } + "'";
        }
        changed += line + '\n';
    }
    return changed;
}

/**
 * The SDK recorded on macOS is the one the compiler tells it uses, which its
 * own configuration may choose. Elsewhere none is recorded.
 */
TEST_F(CliE2ETest, BuildRecordsTheMacOsSdkTheCompilerTells)
{
    writeFile("hello/scrap.toml", ValidManifest);
    writeFile("hello/src/main.cpp", MainSource);
    writeFile("own/c++",
              "#!/bin/sh\n"
              "case \"$*\" in *-dM*) echo '#define __MAC_OS_X_VERSION_MAX_ALLOWED 120300' ;; esac\n"
              "exec '" SCRAP_TEST_CXX "' \"$@\"\n");
    const std::filesystem::path compiler = _root / "own/c++";
    std::filesystem::permissions(compiler, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);

    auto result = runScrap({ "build" }, { "CXX=" + compiler.string() }, _root / "hello", BuildTimeout);

    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string recorded = readFile("hello/build/environment/debug.toml");
#if defined(__APPLE__)
    EXPECT_NE(recorded.find("macos-sdk = '12.3'\n"), std::string::npos) << recorded;
#else
    EXPECT_EQ(recorded.find("macos-sdk"), std::string::npos) << recorded;
#endif
}

/**
 * A build in an environment that is not the one the last build of the
 * profile ran in tells what changed and what it means, once.
 */
TEST_F(CliE2ETest, BuildWarnsOnceOfAnEnvironmentThatChanged)
{
    std::filesystem::create_directories(_root / "work");
    auto created = runScrap({ "new", "hello" }, {}, _root / "work");
    ASSERT_EQ(created.exitCode, 0) << created.stderrText;
    const std::filesystem::path project = _root / "work" / "hello";
    auto first = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;
    EXPECT_EQ(first.stderrText.find("warning:"), std::string::npos) << first.stderrText;
    const std::filesystem::path record = "work/hello/build/environment/debug.toml";
    const std::string recorded = readFile(record);
    const std::string_view item = recorded.contains("glibc = ") ? "glibc" : "macos-sdk";
    ASSERT_TRUE(recorded.contains(std::string{ item } + " = ")) << "neither the version of glibc nor that of the macOS SDK can be told here, so no change of them is warned of; recorded:\n"
                                                                << recorded;
    writeFile(record, withRecordedValue(recorded, item, "0.1"));

    auto changed = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_TRUE(changed.exitedNormally) << changed.stderrText;
    EXPECT_EQ(changed.exitCode, 0) << changed.stderrText;
    EXPECT_NE(changed.stderrText.find("0.1 when this project was last built\nhint: "), std::string::npos) << changed.stderrText;
    EXPECT_EQ(readFile(record), recorded);

    auto again = runScrap({ "build" }, { realCompiler() }, project, BuildTimeout);

    ASSERT_TRUE(again.exitedNormally) << again.stderrText;
    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("warning:"), std::string::npos) << again.stderrText;
}

/**
 * A clang-format of another version than the one scrap format last ran
 * with is told, with what may differ and how to keep another, once.
 */
TEST_F(CliE2ETest, FormatWarnsOnceOfAClangFormatThatChanged)
{
    makeDummy("clang-format", stubClangFormat(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", UnformattedSource);
    const std::vector<std::string> env{ "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin" };
    std::ignore = runScrap({ "format", "--check" }, env, _root);
    EXPECT_EQ(readFile("build/environment/format.toml"), "clang-format = '18.1.3'\n");
    writeFile("build/environment/format.toml", "clang-format = '17.0.6'\n");

    auto changed = runScrap({ "format", "--check" }, env, _root);

    ASSERT_TRUE(changed.exitedNormally) << changed.stderrText;
    EXPECT_NE(changed.stderrText.find("warning: clang-format is 18.1.3, but was 17.0.6 when 'scrap format' last ran here\n"
                                      "hint: files may be formatted differently; review what it changes\n"
                                      "hint: scrap runs the first clang-format on PATH; to keep using another, put it first on PATH\n"),
              std::string::npos)
        << changed.stderrText;

    auto again = runScrap({ "format", "--check" }, env, _root);

    ASSERT_TRUE(again.exitedNormally) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("warning: clang-format"), std::string::npos) << again.stderrText;
}

/**
 * A clang-tidy of another version than the one scrap check last ran with
 * is told as a clang-format is.
 */
TEST_F(CliE2ETest, CheckWarnsOnceOfAClangTidyThatChanged)
{
    makeDummy("clang-tidy", stubClangTidy(_root));
    writeFile("scrap.toml", ValidManifest);
    writeFile("src/main.cpp", MainSource);
    const std::vector<std::string> env{ "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() };
    std::ignore = runScrap({ "check" }, env, _root);
    EXPECT_EQ(readFile("build/environment/check.toml"), "clang-tidy = '18.1.3'\n");
    writeFile("build/environment/check.toml", "clang-tidy = '17.0.6'\n");

    auto changed = runScrap({ "check" }, env, _root);

    ASSERT_TRUE(changed.exitedNormally) << changed.stderrText;
    EXPECT_NE(changed.stderrText.find("warning: clang-tidy is 18.1.3, but was 17.0.6 when 'scrap check' last ran here\n"
                                      "hint: what it reports may differ\n"
                                      "hint: scrap runs the first clang-tidy on PATH; to keep using another, put it first on PATH\n"),
              std::string::npos)
        << changed.stderrText;

    auto again = runScrap({ "check" }, env, _root);

    ASSERT_TRUE(again.exitedNormally) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("warning: clang-tidy"), std::string::npos) << again.stderrText;
}

namespace {

/// The manifest of a library project named mylib, with a public define.
constexpr std::string_view MylibManifest = "[package]\nname = \"mylib\"\nversion = \"0.1.0\"\nstd = \"17\"\n\n"
                                           "[[lib]]\nname = \"mylib\"\n\n"
                                           "[lib.public]\ndefines = [\"MYLIB_SHARED\"]\n";

/// The manifest of the project app with one executable, ending in [dependencies].
constexpr std::string_view AppManifest = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n"
                                         "[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
                                         "[dependencies]\n";

/// An entry point that returns 0 when it gets the answer of mylib and its public define.
constexpr std::string_view MylibUser = "#include <mylib/answer.h>\n"
                                       "#ifndef MYLIB_SHARED\n#error the public settings of mylib are missing\n#endif\n"
                                       "int main() { return mylib::answer() == 42 ? 0 : 1; }\n";

}  // namespace

/**
 * A scrap project at a path is built as a library of the same build, below
 * the build directory of the project, and scrap.lock names it by its path
 * alone. A change to its sources builds it again without changing
 * scrap.lock, and a dependency named otherwise than its project is reported.
 */
TEST_F(CliE2ETest, BuildsAScrapProjectAtAPathAsADependency)
{
    writeFile("mylib/scrap.toml", MylibManifest);
    writeFile("mylib/include/mylib/answer.h", "namespace mylib { int answer(); }\n");
    writeFile("mylib/src/answer.cpp", "#include <mylib/answer.h>\nnamespace mylib { int answer() { return 42; } }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(app / "build" / "debug" / "deps" / "mylib" / "lib" / "libmylib.a"));
    EXPECT_FALSE(std::filesystem::exists(_root / "mylib" / "build"));
    const std::string lockfile = readFile("app/scrap.lock");
    EXPECT_EQ(lockfile, "version = 1\n\n[[dependency]]\nname = 'mylib'\npath = '../mylib'\n");
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);

    writeFile("mylib/src/answer.cpp", "#include <mylib/answer.h>\nnamespace mylib { int answer() { return 41 + 1; } }\n");
    auto again = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(again.exitedNormally) << again.stderrText;
    ASSERT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_NE(again.stderrText.find("Compiling mylib (../mylib/src/answer.cpp)\n"), std::string::npos) << again.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);

    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib2 = { path = \"../mylib\" }\n");
    auto renamed = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(renamed.exitedNormally) << renamed.stderrText;
    EXPECT_NE(renamed.exitCode, 0);
    EXPECT_NE(renamed.stderrText.find("error: the dependency 'mylib2' of 'app' at '../mylib' is the project 'mylib'\n"), std::string::npos) << renamed.stderrText;
}

/**
 * A dependency with a definition is built from the sources it lists alone,
 * with its own settings and its public ones, at the standard of the project
 * that declares it, and scrap.lock names it by its path.
 */
TEST_F(CliE2ETest, BuildsADependencyFromItsDefinition)
{
    // The tree of a library that compiles its sources through one file, with
    // a program beside them, as upstream trees often are.
    writeFile("upstream/src/all.cc", "#include \"half.cc\"\n#include \"answer.cc\"\n");
    writeFile("upstream/src/half.cc", "#include \"internal.h\"\n#include <upstream/answer.h>\nnamespace upstream { int half() { return HALF; } }\n");
    writeFile("upstream/src/answer.cc",
              "#include <upstream/answer.h>\nstatic_assert(__cplusplus == 202002L);\nnamespace upstream { int answer() { return half() * 2; } }\n");
    writeFile("upstream/src/main.cc", "int main() { return 3; }\n");
    writeFile("upstream/private/internal.h", "#define HALF 21\n");
    writeFile("upstream/include/upstream/answer.h", "namespace upstream { int half(); int answer(); }\n");
    writeFile("app/scrap.toml",
              "[package]\nname = \"app\"\nversion = \"0.1.0\"\nstd = \"20\"\n\n[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
              "[dependencies.upstream]\npath = \"../upstream\"\n\n"
              "[dependencies.upstream.lib]\nsrc = [\"src/all.cc\"]\ninclude-dirs = [\"private\"]\n\n"
              "[dependencies.upstream.lib.public]\ninclude-dirs = [\"include\"]\ndefines = [\"UPSTREAM_SHARED\"]\n");
    writeFile("app/src/main.cpp",
              "#include <upstream/answer.h>\n"
              "#ifndef UPSTREAM_SHARED\n#error the public settings of upstream are missing\n#endif\n"
              "#ifdef HALF\n#error the private settings of upstream reached its user\n#endif\n"
              "int main() { return upstream::answer() == 42 ? 0 : 1; }\n");
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Compiling upstream (../upstream/src/all.cc)\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("../upstream/src/half.cc"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("../upstream/src/main.cc"), std::string::npos) << result.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(app / "build" / "debug" / "deps" / "upstream" / "lib" / "libupstream.a"));
    EXPECT_FALSE(std::filesystem::exists(_root / "upstream" / "build"));
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n\n[[dependency]]\nname = 'upstream'\npath = '../upstream'\n");
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

/**
 * A definition a dependency declares is built at the standard of that
 * dependency rather than of the project.
 */
TEST_F(CliE2ETest, BuildsADefinitionADependencyDeclaresAtTheStandardOfThatDependency)
{
    writeFile("upstream/src/all.cc", "static_assert(__cplusplus == 201703L);\nint upstreamAnswer() { return 42; }\n");
    writeFile("mylib/scrap.toml",
              std::string{ MylibManifest } + "\n[dependencies.upstream]\npath = \"../upstream\"\n\n[dependencies.upstream.lib]\nsrc = [\"src/all.cc\"]\n");
    writeFile("mylib/include/mylib/answer.h", "namespace mylib { int answer(); }\n");
    writeFile("mylib/src/answer.cpp", "#include <mylib/answer.h>\nint upstreamAnswer();\nnamespace mylib { int answer() { return upstreamAnswer(); } }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Compiling upstream (../upstream/src/all.cc)\n"), std::string::npos) << result.stderrText;
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

/**
 * The library of a dependency leaves out the entry points of its own
 * executables, as the library of a project does.
 */
TEST_F(CliE2ETest, LeavesTheEntryPointOfAnExecutableOfADependencyOutOfItsLibrary)
{
    writeFile("mylib/scrap.toml", std::string{ MylibManifest } + "\n[[bin]]\nname = \"mytool\"\nsrc = \"src/main.cpp\"\n");
    writeFile("mylib/include/mylib/answer.h", "namespace mylib { int answer(); }\n");
    writeFile("mylib/src/answer.cpp", "#include <mylib/answer.h>\nnamespace mylib { int answer() { return 42; } }\n");
    writeFile("mylib/src/main.cpp", "int main() { return 3; }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_NE(result.stderrText.find("Compiling mylib (../mylib/src/answer.cpp)\n"), std::string::npos) << result.stderrText;
    EXPECT_EQ(result.stderrText.find("../mylib/src/main.cpp"), std::string::npos) << result.stderrText;
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

/**
 * A standard the project of a dependency states that the compiler cannot
 * build is reported before anything is compiled, naming the dependency and
 * its manifest, while the standard of the project passes.
 */
TEST_F(CliE2ETest, BuildReportsAStandardOfADependencyTheCompilerCannotBuild)
{
    // The compiler answers as gcc 13, which builds C++23 but has no C++26.
    writeFile("mylib/scrap.toml", "[package]\nname = \"mylib\"\nversion = \"0.1.0\"\nstd = \"26\"\n\n[[lib]]\nname = \"mylib\"\n");
    writeFile("mylib/src/answer.cpp", "int answer() { return 42; }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", MainSource);
    makeDummy("gcc13-c++",
              "case \"$*\" in *-dM*) printf '#define __GNUC__ 13\\n#define __GNUC_MINOR__ 3\\n';; esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "gcc13-c++").string();
    const std::filesystem::path app = _root / "app";

    const std::string report = "error: '" + compiler + "' does not support C++26, which the dependency 'mylib' states\n"
                                                       "hint: use a newer compiler, or set std in ../mylib/scrap.toml to an older standard\n";

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, app);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText, "Using the system compiler '" + compiler + "' (from CXX)\n" + report);
}

/**
 * A standard of the project the compiler cannot build is reported once for
 * a dependency built from its definition, which takes that standard.
 */
TEST_F(CliE2ETest, BuildReportsTheStandardOfTheProjectOnceForADependencyFromItsDefinition)
{
    // The compiler answers as gcc 13, which builds C++23 but has no C++26.
    writeFile("upstream/src/all.cc", "int answer() { return 42; }\n");
    writeFile("app/scrap.toml",
              "[package]\nname = \"app\"\nversion = \"0.1.0\"\nstd = \"26\"\n\n[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
              "[dependencies.upstream]\npath = \"../upstream\"\n\n[dependencies.upstream.lib]\nsrc = [\"src/all.cc\"]\n");
    writeFile("app/src/main.cpp", MainSource);
    makeDummy("gcc13-c++",
              "case \"$*\" in *-dM*) printf '#define __GNUC__ 13\\n#define __GNUC_MINOR__ 3\\n';; esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "gcc13-c++").string();
    const std::filesystem::path app = _root / "app";

    const std::string report = "error: '" + compiler + "' does not support C++26\n"
                                                       "hint: use a newer compiler, or set std in scrap.toml to an older standard\n";

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, app);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText, "Using the system compiler '" + compiler + "' (from CXX)\n" + report);
}

/**
 * A standard of a dependency the compiler cannot build is reported once,
 * naming that dependency, for a definition it declares, which takes that
 * standard.
 */
TEST_F(CliE2ETest, BuildReportsTheStandardOfADependencyOnceForADefinitionItDeclares)
{
    // The compiler answers as gcc 13, which builds C++23 but has no C++26.
    writeFile("upstream/src/all.cc", "int upstreamAnswer() { return 42; }\n");
    writeFile("mylib/scrap.toml",
              "[package]\nname = \"mylib\"\nversion = \"0.1.0\"\nstd = \"26\"\n\n[[lib]]\nname = \"mylib\"\n\n"
              "[dependencies.upstream]\npath = \"../upstream\"\n\n[dependencies.upstream.lib]\nsrc = [\"src/all.cc\"]\n");
    writeFile("mylib/src/answer.cpp", "int answer() { return 42; }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", MainSource);
    makeDummy("gcc13-c++",
              "case \"$*\" in *-dM*) printf '#define __GNUC__ 13\\n#define __GNUC_MINOR__ 3\\n';; esac\n"
              "exit 0");
    const std::string compiler = (std::filesystem::canonical(_root) / "bin" / "gcc13-c++").string();
    const std::filesystem::path app = _root / "app";

    const std::string report = "error: '" + compiler + "' does not support C++26, which the dependency 'mylib' states\n"
                                                       "hint: use a newer compiler, or set std in ../mylib/scrap.toml to an older standard\n";

    auto result = runScrap({ "build" }, { "CXX=" + compiler }, app);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_EQ(result.stderrText, "Using the system compiler '" + compiler + "' (from CXX)\n" + report);
}

/**
 * The public settings of a dependency of a dependency reach the project only
 * when the dependency in between declares it with public = true.
 */
TEST_F(CliE2ETest, PassesOnTheSettingsOfADependencyOfADependencyOnlyWhenPublic)
{
    writeFile("b/scrap.toml", "[package]\nname = \"b\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"b\"\n");
    writeFile("b/include/b.h", "inline int fromB() { return 2; }\n");
    writeFile("b/src/b.cpp", "#include <b.h>\nint unusedB() { return fromB(); }\n");
    const std::string aManifest = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"a\"\n\n[dependencies]\n";
    writeFile("a/scrap.toml", aManifest + "b = { path = \"../b\" }\n");
    writeFile("a/include/a.h", "#include <b.h>\ninline int fromA() { return fromB(); }\n");
    writeFile("a/src/a.cpp", "#include <a.h>\nint unusedA() { return fromA(); }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "a = { path = \"../a\" }\n");
    writeFile("app/src/main.cpp", "#include <a.h>\nint main() { return fromA() == 2 ? 0 : 1; }\n");
    const std::filesystem::path app = _root / "app";

    auto hidden = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(hidden.exitedNormally) << hidden.stderrText;
    EXPECT_NE(hidden.exitCode, 0) << hidden.stderrText;
    EXPECT_NE(hidden.stderrText.find("b.h"), std::string::npos) << hidden.stderrText;

    writeFile("a/scrap.toml", aManifest + "b = { path = \"../b\", public = true }\n");
    auto shown = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(shown.exitedNormally) << shown.stderrText;
    EXPECT_EQ(shown.exitCode, 0) << shown.stderrText;
}

/**
 * The library and the executable of a project both use its dependencies,
 * which are built with the one target asked for.
 */
TEST_F(CliE2ETest, LetsTheLibraryAndTheExecutableOfAProjectUseADependency)
{
    writeFile("mylib/scrap.toml", MylibManifest);
    writeFile("mylib/include/mylib/answer.h", "namespace mylib { int answer(); }\n");
    writeFile("mylib/src/answer.cpp", "#include <mylib/answer.h>\nnamespace mylib { int answer() { return 42; } }\n");
    writeFile("app/scrap.toml",
              "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[[bin]]\nname = \"app\"\nsrc = \"src/main.cpp\"\n\n"
              "[[lib]]\nname = \"core\"\n\n[dependencies]\nmylib = { path = \"../mylib\" }\n");
    writeFile("app/src/core.cpp", "#include <mylib/answer.h>\nint twice() { return mylib::answer() * 2; }\n");
    writeFile("app/src/main.cpp", "#include <mylib/answer.h>\nint twice();\nint main() { return twice() == mylib::answer() * 2 ? 0 : 1; }\n");
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build", "--target", "app" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

/**
 * A lockfile of a format this scrap does not read asks for an update, and a
 * dependency with nothing that says how to build it asks for a definition.
 */
TEST_F(CliE2ETest, ReportsALockfileItCannotReadAndADependencyItCannotBuild)
{
    writeFile("mylib/scrap.toml", MylibManifest);
    writeFile("mylib/src/answer.cpp", "int answer() { return 42; }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", "int main() { return 0; }\n");
    writeFile("app/scrap.lock", "version = 2\n");
    const std::filesystem::path app = _root / "app";

    auto newer = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(newer.exitedNormally) << newer.stderrText;
    EXPECT_NE(newer.exitCode, 0);
    EXPECT_NE(newer.stderrText.find("is format 2, which this version of scrap does not read; update scrap"), std::string::npos) << newer.stderrText;

    std::filesystem::remove(app / "scrap.lock");
    writeFile("headers/include/headers.h", "\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "headers = { path = \"../headers\" }\n");
    auto bare = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(bare.exitedNormally) << bare.stderrText;
    EXPECT_NE(bare.exitCode, 0);
    EXPECT_NE(bare.stderrText.find("hint: define how to build it in [dependencies.headers.lib]"), std::string::npos) << bare.stderrText;
}

/**
 * A key a dependency does not take lists the keys it does, and a key a
 * later scrap reads asks for an update.
 */
TEST_F(CliE2ETest, ReportsADependencyKeyItDoesNotRead)
{
    writeFile("app/scrap.toml", std::string{ AppManifest } + "fmt = { git = \"https://example.com/fmt.git\", tags = \"v2.5.0\" }\n");
    writeFile("app/src/main.cpp", "int main() { return 0; }\n");
    const std::filesystem::path app = _root / "app";

    auto unknown = runScrap({ "build" }, { realCompiler() }, app);

    ASSERT_TRUE(unknown.exitedNormally) << unknown.stderrText;
    EXPECT_NE(unknown.exitCode, 0);
    EXPECT_NE(unknown.stderrText.find("tags"), std::string::npos) << unknown.stderrText;
    EXPECT_NE(unknown.stderrText.find("dependencies.fmt.tags: unknown key; expected one of git tag branch rev url sha256 path public build libs cmake-args lib"), std::string::npos) << unknown.stderrText;

    writeFile("app/scrap.toml", std::string{ AppManifest } + "fmt = { git = \"https://example.com/fmt.git\", features = [\"x\"] }\n");
    auto later = runScrap({ "build" }, { realCompiler() }, app);

    ASSERT_TRUE(later.exitedNormally) << later.stderrText;
    EXPECT_NE(later.exitCode, 0);
    EXPECT_NE(later.stderrText.find("update scrap"), std::string::npos) << later.stderrText;
}

/**
 * A project left without dependencies has its scrap.lock removed.
 */
TEST_F(CliE2ETest, RemovesTheLockfileOfAProjectWithoutDependencies)
{
    writeFile("mylib/scrap.toml", MylibManifest);
    writeFile("mylib/src/answer.cpp", "int answer() { return 42; }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", "int main() { return 0; }\n");
    const std::filesystem::path app = _root / "app";

    auto with = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);
    ASSERT_EQ(with.exitCode, 0) << with.stderrText;
    ASSERT_TRUE(std::filesystem::exists(app / "scrap.lock"));

    writeFile("app/scrap.toml", AppManifest);
    auto without = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_EQ(without.exitCode, 0) << without.stderrText;
    EXPECT_FALSE(std::filesystem::exists(app / "scrap.lock"));
}

/**
 * scrap check analyzes the sources of the project alone; those of its
 * dependencies are compiled into the database but not analyzed.
 */
TEST_F(CliE2ETest, CheckLeavesTheSourcesOfDependenciesUnanalyzed)
{
    makeDummy("clang-tidy", stubClangTidy(_root));
    writeFile("mylib/scrap.toml", MylibManifest);
    writeFile("mylib/src/answer.cpp", "int answer() { return 42; }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", "int main() { return 0; }\n");
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "check", "-j", "1" }, { "PATH=" + (_root / "bin").string() + ":/usr/bin:/bin", realCompiler() }, app);

    ASSERT_TRUE(result.exitedNormally);
    EXPECT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(readFile("check-calls"), "--quiet -p=build/debug src/main.cpp\n");
    EXPECT_NE(readFile("app/build/debug/compile_commands.json").find("\"file\": \"../mylib/src/answer.cpp\""), std::string::npos);
}

namespace {

/**
 * A tar file that holds each of @p files, by its path below the directory
 * @p top, as the archive of a release wraps its tree.
 */
std::string tarBelow(const std::string& top, const std::map<std::string, std::string>& files)
{
    std::string tar = scrap::TestTar::directoryEntry(top + "/");
    for (const auto& [path, content] : files) {
        tar += scrap::TestTar::fileEntry(top + "/" + path, content);
    }
    return tar + scrap::TestTar::endMarker();
}

/**
 * The tree of the library mylib as its release wraps it.
 */
std::string mylibRelease()
{
    return tarBelow("mylib-0.1.0",
                    { { "scrap.toml", std::string{ MylibManifest } },
                      { "include/mylib/answer.h", "namespace mylib { int answer(); }\n" },
                      { "src/answer.cpp", "#include <mylib/answer.h>\nnamespace mylib { int answer() { return 42; } }\n" } });
}

}  // namespace

/**
 * A dependency fetched from a URL is unpacked below SCRAP_HOME and built:
 * without its sha256 it is used with a warning and scrap.lock fixes the hash
 * of its archive, another sha256 refuses it, and an xz archive of the same
 * tree is read as the gzip one is.
 */
TEST_F(CliE2ETest, BuildsADependencyFetchedFromAUrl)
{
    const std::string gz = scrap::TestSupport::storedGz(mylibRelease());
    const std::string xz = scrap::TestSupport::storedXz(mylibRelease());
    scrap::TestSupport::HttpTestServer server({ { "/mylib.tar.gz", scrap::TestSupport::answerWith(gz) }, { "/mylib.tar.xz", scrap::TestSupport::answerWith(xz) } });
    const std::string gzUrl = server.url("/mylib.tar.gz");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { url = \"" + gzUrl + "\" }\n");
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string warning = "warning: the dependency 'mylib' of 'app' from '" + gzUrl + "' states no sha256, so its archive is used as fetched\n";
    const std::string hint = "hint: add sha256 = \"" + sha256Of(gz) + "\" to it to have the archive checked\n";
    EXPECT_NE(result.stderrText.find(warning + hint), std::string::npos) << result.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n\n[[dependency]]\nhash = 'sha256:" + sha256Of(gz) + "'\nname = 'mylib'\nurl = '" + gzUrl + "'\n");
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);

    const std::string other(64, '0');
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { url = \"" + gzUrl + "\", sha256 = \"" + other + "\" }\n");
    std::filesystem::remove_all(app / "build");
    std::filesystem::remove_all(_root / "sources");
    auto refused = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(refused.exitedNormally) << refused.stderrText;
    EXPECT_NE(refused.exitCode, 0);
    EXPECT_NE(refused.stderrText.find("error: cannot fetch the dependency 'mylib' of 'app' from '" + gzUrl + "': its archive has the SHA-256 " + sha256Of(gz) + ", not " + other + "\n"),
              std::string::npos)
        << refused.stderrText;

    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { url = \"" + server.url("/mylib.tar.xz") + "\", sha256 = \"" + sha256Of(xz) + "\" }\n");
    auto fromXz = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(fromXz.exitedNormally) << fromXz.stderrText;
    ASSERT_EQ(fromXz.exitCode, 0) << fromXz.stderrText;
    EXPECT_EQ(fromXz.stderrText.find("warning:"), std::string::npos) << fromXz.stderrText;
}

/**
 * A path a fetched dependency declares inside its archive is built as a part
 * of it, with no line of its own in scrap.lock; one outside its archive
 * stops the build, naming the declaration.
 */
TEST_F(CliE2ETest, BuildsAPathInsideAFetchedDependencyAsPartOfIt)
{
    const std::string inside = scrap::TestSupport::storedGz(
        tarBelow("mylib-0.1.0",
                 { { "scrap.toml", std::string{ MylibManifest } + "\n[dependencies]\ncore = { path = \"libs/core\" }\n" },
                   { "include/mylib/answer.h", "namespace mylib { int answer(); }\n" },
                   { "src/answer.cpp", "#include <core/half.h>\n#include <mylib/answer.h>\nnamespace mylib { int answer() { return core::half() * 2; } }\n" },
                   { "libs/core/scrap.toml", "[package]\nname = \"core\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"core\"\n" },
                   { "libs/core/include/core/half.h", "namespace core { int half(); }\n" },
                   { "libs/core/src/half.cpp", "#include <core/half.h>\nnamespace core { int half() { return 21; } }\n" } }));
    const std::string outside = scrap::TestSupport::storedGz(
        tarBelow("mylib-0.1.0", { { "scrap.toml", std::string{ MylibManifest } + "\n[dependencies]\ncore = { path = \"../other\" }\n" } }));
    scrap::TestSupport::HttpTestServer server({ { "/inside.tar.gz", scrap::TestSupport::answerWith(inside) }, { "/outside.tar.gz", scrap::TestSupport::answerWith(outside) } });
    const std::string insideUrl = server.url("/inside.tar.gz");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { url = \"" + insideUrl + "\", sha256 = \"" + sha256Of(inside) + "\" }\n");
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n\n[[dependency]]\nhash = 'sha256:" + sha256Of(inside) + "'\nname = 'mylib'\nurl = '" + insideUrl + "'\n");
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);

    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { url = \"" + server.url("/outside.tar.gz") + "\", sha256 = \"" + sha256Of(outside) + "\" }\n");
    auto stopped = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(stopped.exitedNormally) << stopped.stderrText;
    EXPECT_NE(stopped.exitCode, 0);
    EXPECT_NE(stopped.stderrText.find("' is outside the fetched dependency 'mylib'\n"), std::string::npos) << stopped.stderrText;
    EXPECT_NE(stopped.stderrText.find("error: the dependency 'core' of 'mylib' at '"), std::string::npos) << stopped.stderrText;
}

namespace {

/**
 * Commit, in @p repository, the library mylib with @p dependencies added to
 * its manifest and an answer that is @p answer.
 */
std::string commitMylib(const scrap::TestSupport::GitTestRepository& repository, const std::string& answer, const std::string& dependencies = {})
{
    repository.write("scrap.toml", std::string{ MylibManifest } + dependencies);
    repository.write("include/mylib/answer.h", "namespace mylib { int answer(); }\n");
    repository.write("src/answer.cpp", "#include <mylib/answer.h>\nnamespace mylib { int answer() { return " + answer + "; } }\n");
    return repository.commit();
}

/**
 * The lines of scrap.lock for the dependency @p name at @p commit of
 * @p repository, where @p point is what names it, such as tag = 'v1'.
 */
std::string lockedGit(const std::string& name, const scrap::TestSupport::GitTestRepository& repository, const std::string& commit, const std::string& point)
{
    const bool isBranch = point.starts_with("branch");
    return "\n[[dependency]]\n" + (isBranch ? point + "\n" : std::string{}) + "commit = '" + commit + "'\ngit = '" + repository.url() + "'\nname = '" + name + "'\n" + (isBranch ? std::string{} : point + "\n");
}

}  // namespace

/**
 * A library of headers alone at a tag and a scrap project on a branch are
 * fetched with git and built, and scrap.lock fixes the commit of each. The
 * one on the branch stays at its commit when the branch moves, also while
 * the other is moved to another tag.
 */
TEST_F(CliE2ETest, BuildsDependenciesFetchedWithGit)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string mylibCommit = commitMylib(mylib, "42");
    const scrap::TestSupport::GitTestRepository headers{ _root / "headers.git" };
    headers.write("include/headers/value.h", "#define HEADERS_VALUE 1\n");
    const std::string first = headers.commit();
    headers.git("tag -a -m first v1");
    const auto declare = [&](const std::string& tag) {
        writeFile("app/scrap.toml",
                  std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", branch = \"main\" }\n" + "[dependencies.headers]\ngit = \"" + headers.url() + "\"\ntag = \"" + tag + "\"\n[dependencies.headers.lib.public]\ninclude-dirs = [\"include\"]\n");
    };
    declare("v1");
    writeFile("app/src/main.cpp", "#include <headers/value.h>\n" + std::string{ MylibUser } + "static_assert(HEADERS_VALUE > 0);\n");
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    const std::string mylibLocked = lockedGit("mylib", mylib, mylibCommit, "branch = 'main'");
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n" + lockedGit("headers", headers, first, "tag = 'v1'") + mylibLocked);
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);

    commitMylib(mylib, "0");
    headers.write("include/headers/value.h", "#define HEADERS_VALUE 2\n");
    const std::string second = headers.commit();
    headers.git("tag v2");
    declare("v2");
    auto moved = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(moved.exitedNormally) << moved.stderrText;
    ASSERT_EQ(moved.exitCode, 0) << moved.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n" + lockedGit("headers", headers, second, "tag = 'v2'") + mylibLocked);
    ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

/**
 * A dependency that makes errors of its warnings, also for what uses it,
 * builds when it is fetched, and fails as it says at a path of this machine.
 */
TEST_F(CliE2ETest, BuildsAFetchedDependencyThatMakesErrorsOfItsWarnings)
{
    const std::string manifest = "[package]\nname = \"mylib\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"mylib\"\ncompile-flags = [\"-Werror\"]\n\n[lib.public]\ncpp-compile-flags = [\"-Werror\"]\n";
    const std::string header = "namespace mylib { int answer(); }\n";
    const std::string source = "#include <mylib/answer.h>\nnamespace mylib { int answer() { int unused; return 42; } }\n";
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    mylib.write("scrap.toml", manifest);
    mylib.write("include/mylib/answer.h", header);
    mylib.write("src/answer.cpp", source);
    const std::string commit = mylib.commit();
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", rev = \"" + commit + "\" }\n");
    writeFile("app/src/main.cpp", "#include <mylib/answer.h>\nint main() { int mine; return mylib::answer() - 42; }\n");
    const std::filesystem::path app = _root / "app";

    auto fetched = runScrap({ "run" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(fetched.exitedNormally) << fetched.stderrText;
    EXPECT_EQ(fetched.exitCode, 0) << fetched.stderrText;
    const std::filesystem::path warnings = std::filesystem::canonical(app) / "build" / "debug" / "deps" / "mylib" / "warnings.txt";
    EXPECT_NE(fetched.stderrText.find("warning: building the dependency 'mylib' gave 1 warning\nhint: read them in '" + warnings.string() + "'\n"), std::string::npos) << fetched.stderrText;
    EXPECT_NE(fetched.stderrText.find("src/main.cpp:2:"), std::string::npos) << fetched.stderrText;
    EXPECT_EQ(fetched.stderrText.find("answer.cpp:2:"), std::string::npos) << fetched.stderrText;
    EXPECT_NE(readFile("app/build/debug/deps/mylib/warnings.txt").find("answer.cpp:2:"), std::string::npos);

    auto again = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(again.exitedNormally) << again.stderrText;
    EXPECT_EQ(again.exitCode, 0);
    EXPECT_EQ(again.stderrText.find("warning:"), std::string::npos) << again.stderrText;
    EXPECT_TRUE(std::filesystem::exists(warnings));

    writeFile("mylib/scrap.toml", manifest);
    writeFile("mylib/include/mylib/answer.h", header);
    writeFile("mylib/src/answer.cpp", source);
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    auto local = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(local.exitedNormally) << local.stderrText;
    EXPECT_NE(local.exitCode, 0);
    EXPECT_NE(local.stderrText.find("error: failed to compile"), std::string::npos) << local.stderrText;
}

/**
 * A build that compiles only some sources of a fetched dependency tells the
 * warnings of all of them, as one that goes on after a build that stopped.
 */
TEST_F(CliE2ETest, KeepsTheWarningsOfSourcesItDoesNotCompileAgain)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    mylib.write("scrap.toml", "[package]\nname = \"mylib\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"mylib\"\n");
    mylib.write("src/warns.cpp", "int warns() { int unused; return 1; }\n");
    mylib.write("src/clean.cpp", "int clean() { return 2; }\n");
    const std::string commit = mylib.commit();
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", rev = \"" + commit + "\" }\n");
    writeFile("app/src/main.cpp", "int main() { return 0; }\n");
    const std::filesystem::path app = _root / "app";
    const std::filesystem::path directory = app / "build" / "debug" / "deps" / "mylib";
    const std::string told = "warning: building the dependency 'mylib' gave 1 warning\n";
    auto whole = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);
    ASSERT_TRUE(whole.exitedNormally) << whole.stderrText;
    ASSERT_NE(whole.stderrText.find(told), std::string::npos) << whole.stderrText;
    ASSERT_TRUE(std::filesystem::remove(directory / "obj" / "mylib" / "src" / "clean.cpp.o"));

    auto rest = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(rest.exitedNormally) << rest.stderrText;
    EXPECT_EQ(rest.exitCode, 0) << rest.stderrText;
    EXPECT_EQ(rest.stderrText.find("warns.cpp"), std::string::npos) << rest.stderrText;
    EXPECT_NE(rest.stderrText.find(told), std::string::npos) << rest.stderrText;
    EXPECT_NE(readFile("app/build/debug/deps/mylib/warnings.txt").find("warns.cpp:1:"), std::string::npos);

    // As a build that was stopped before it told of them leaves it.
    ASSERT_TRUE(std::filesystem::remove(directory / "warnings.txt"));
    auto untold = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);
    auto afterwards = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(untold.exitedNormally && afterwards.exitedNormally);
    EXPECT_EQ(untold.stderrText.find("Compiling"), std::string::npos) << untold.stderrText;
    EXPECT_NE(untold.stderrText.find(told), std::string::npos) << untold.stderrText;
    EXPECT_EQ(afterwards.stderrText.find(told), std::string::npos) << afterwards.stderrText;
}

/**
 * A repository that is not there is reported with what git wrote, and a
 * missing git command with how to go on.
 */
TEST_F(CliE2ETest, ReportsAGitDependencyItCannotFetch)
{
    const std::string url = "file://" + (_root / "nowhere").string();
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + url + "\", tag = \"v1\" }\n");
    writeFile("app/src/main.cpp", "int main() { return 0; }\n");
    const std::filesystem::path app = _root / "app";

    auto missing = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(missing.exitedNormally) << missing.stderrText;
    EXPECT_EQ(missing.exitCode, 1);
    EXPECT_NE(missing.stderrText.find("error: cannot fetch the dependency 'mylib' of 'app' from '" + url + "' at tag 'v1': git exited with status 128\nnote: git wrote:\n"), std::string::npos) << missing.stderrText;
    EXPECT_NE(missing.stderrText.find("hint: check that git ls-remote '" + url + "' succeeds\n"), std::string::npos) << missing.stderrText;
    EXPECT_FALSE(std::filesystem::exists(app / "build" / "debug" / "bin"));

    std::filesystem::create_directories(_root / "empty");
    auto without = runScrap({ "build" }, { realCompiler(), "PATH=" + (_root / "empty").string() }, app, BuildTimeout);

    ASSERT_TRUE(without.exitedNormally) << without.stderrText;
    EXPECT_EQ(without.exitCode, 1);
    EXPECT_NE(without.stderrText.find("at tag 'v1': there is no git command on PATH\nhint: install git, and run the command again\n"), std::string::npos) << without.stderrText;
}

/**
 * Two dependencies that ask for one name at two commits stop the build,
 * which says what each asked for.
 */
TEST_F(CliE2ETest, ReportsAGitDependencyAskedForAtTwoCommits)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string first = commitMylib(mylib, "1");
    const std::string second = commitMylib(mylib, "2");
    const auto writeUser = [&](const std::string& name, const std::string& commit) {
        writeFile(name + "/scrap.toml", "[package]\nname = \"" + name + "\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"" + name + "\"\n\n[dependencies]\nmylib = { git = \"" + mylib.url() + "\", rev = \"" + commit + "\" }\n");
        writeFile(name + "/src/" + name + ".cpp", "int " + name + "() { return 0; }\n");
    };
    writeUser("x", first);
    writeUser("y", second);
    writeFile("app/scrap.toml", std::string{ AppManifest } + "x = { path = \"../x\" }\ny = { path = \"../y\" }\n");
    writeFile("app/src/main.cpp", "int main() { return 0; }\n");
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 1);
    const std::string from = "' from '" + mylib.url() + "' at commit '";
    EXPECT_NE(result.stderrText.find("error: the name 'mylib' names two projects: the dependency 'mylib' of 'x" + from + first + "', and the dependency 'mylib' of 'y" + from + second + "'\n"), std::string::npos) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(app / "build" / "debug" / "bin"));
}

/**
 * The submodules of a git dependency come with it, every file as git records
 * it, and scrap.lock fixes the commit of the dependency alone.
 */
TEST_F(CliE2ETest, BuildsAGitDependencyWithASubmodule)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository part{ _root / "part.git" };
    part.write("include/part/value.h", "#define PART_VALUE 42\n");
    const std::string partCommit = part.commit();
    const scrap::TestSupport::GitTestRepository whole{ _root / "whole.git" };
    whole.write(".gitattributes", "* text eol=crlf\n");
    whole.write(".gitmodules", "[submodule \"part\"]\n\tpath = deps/part\n\turl = ../part.git\n");
    whole.write("include/whole/value.h", "#include <part/value.h>\n");
    whole.git("add .gitattributes .gitmodules include");
    whole.git("update-index --add --cacheinfo 160000," + partCommit + ",deps/part");
    whole.git("commit -q -m whole");
    const std::string commit = whole.git("rev-parse HEAD");
    writeFile(".gitconfig", "[protocol \"file\"]\n\tallow = always\n");
    writeFile("app/scrap.toml",
              std::string{ AppManifest } + "[dependencies.whole]\ngit = \"" + whole.url() + "\"\n[dependencies.whole.lib.public]\ninclude-dirs = [\"include\", \"deps/part/include\"]\n");
    writeFile("app/src/main.cpp", "#include <whole/value.h>\nint main() { return PART_VALUE == 42 ? 0 : 1; }\n");
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler(), "GIT_CONFIG_GLOBAL=" + (_root / ".gitconfig").string() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n\n[[dependency]]\ncommit = '" + commit + "'\ngit = '" + whole.url() + "'\nname = 'whole'\n");
    EXPECT_EQ(readFile("sources/git/" + commit + "/include/whole/value.h"), "#include <part/value.h>\n");
    auto ran = runProgram({ (app / "build" / "debug" / "bin" / "app").string() }, {}, app);
    ASSERT_TRUE(ran.exitedNormally);
    EXPECT_EQ(ran.exitCode, 0);
}

/**
 * A path a git dependency declares inside its repository is built as a part
 * of it, with no line of its own in scrap.lock; one outside stops the build,
 * naming the declaration.
 */
TEST_F(CliE2ETest, BuildsAPathInsideAGitDependencyAsPartOfIt)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    mylib.write("libs/core/scrap.toml", "[package]\nname = \"core\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"core\"\n");
    mylib.write("libs/core/include/core/half.h", "namespace core { int half(); }\n");
    mylib.write("libs/core/src/half.cpp", "#include <core/half.h>\nnamespace core { int half() { return 21; } }\n");
    mylib.write("src/twice.cpp", "#include <core/half.h>\nint twice() { return core::half() * 2; }\n");
    const std::string inside = commitMylib(mylib, "42", "\n[dependencies]\ncore = { path = \"libs/core\" }\n");
    const std::string outside = commitMylib(mylib, "42", "\n[dependencies]\nother = { path = \"../other\" }\n");
    const auto declare = [&](const std::string& commit) {
        writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", rev = \"" + commit + "\" }\n");
    };
    declare(inside);
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";

    auto result = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    ASSERT_EQ(result.exitCode, 0) << result.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n" + lockedGit("mylib", mylib, inside, "rev = '" + inside + "'"));
    EXPECT_TRUE(std::filesystem::is_regular_file(app / "build" / "debug" / "deps" / "core" / "lib" / "libcore.a"));

    declare(outside);
    auto stopped = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    ASSERT_TRUE(stopped.exitedNormally) << stopped.stderrText;
    EXPECT_EQ(stopped.exitCode, 1);
    EXPECT_NE(stopped.stderrText.find("error: the dependency 'other' of 'mylib' at '"), std::string::npos) << stopped.stderrText;
    EXPECT_NE(stopped.stderrText.find("' is outside the fetched dependency 'mylib'\n"), std::string::npos) << stopped.stderrText;
}

/**
 * Two projects that build at once with one git dependency the store does not
 * hold both build it, from the commit scrap.lock names.
 */
TEST_F(CliE2ETest, BuildsTwoProjectsWithOneGitDependencyAtOnce)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string commit = commitMylib(mylib, "42");
    for (const std::string project : { "one", "two" }) {
        writeFile(project + "/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\" }\n");
        writeFile(project + "/src/main.cpp", MylibUser);
    }
    ProcessOutput one;
    ProcessOutput two;

    std::thread first([&] {
        one = runScrap({ "build" }, { realCompiler() }, _root / "one", BuildTimeout);
    });
    std::thread second([&] {
        two = runScrap({ "build" }, { realCompiler() }, _root / "two", BuildTimeout);
    });
    first.join();
    second.join();

    EXPECT_EQ(one.exitCode, 0) << one.stderrText;
    EXPECT_EQ(two.exitCode, 0) << two.stderrText;
    const std::string lockfile = "version = 1\n\n[[dependency]]\ncommit = '" + commit + "'\ngit = '" + mylib.url() + "'\nname = 'mylib'\n";
    EXPECT_EQ(readFile("one/scrap.lock"), lockfile);
    EXPECT_EQ(readFile("two/scrap.lock"), lockfile);
    EXPECT_TRUE(std::filesystem::is_directory(_root / "sources" / "git" / commit));
}

/**
 * With --locked, a build, a run and a check stop before compiling while
 * scrap.lock is not as the project has its dependencies, and leave it as it
 * is; they go on once it is.
 */
TEST_F(CliE2ETest, StopsWhenALockedLockfileHasToBeUpdated)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    commitMylib(mylib, "42");
    mylib.git("tag v1");
    mylib.git("tag v2");
    const auto declare = [&](const std::string& tag) {
        writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", tag = \"" + tag + "\" }\n");
    };
    declare("v1");
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";

    for (const std::string command : { "build", "run", "check" }) {
        auto unlocked = runScrap({ command, "--locked" }, { realCompiler() }, app, BuildTimeout);

        ASSERT_TRUE(unlocked.exitedNormally) << unlocked.stderrText;
        EXPECT_NE(unlocked.exitCode, 0) << command;
        EXPECT_NE(unlocked.stderrText.find("at tag 'v1': scrap.lock does not fix it, and --locked forbids updating that file\n"), std::string::npos) << command << unlocked.stderrText;
    }
    EXPECT_FALSE(std::filesystem::exists(app / "scrap.lock"));
    EXPECT_FALSE(std::filesystem::exists(app / "build"));

    ASSERT_EQ(runScrap({ "build" }, { realCompiler() }, app, BuildTimeout).exitCode, 0);
    const std::string lockfile = readFile("app/scrap.lock");
    auto locked = runScrap({ "build", "--locked" }, { realCompiler() }, app, BuildTimeout);
    EXPECT_EQ(locked.exitCode, 0) << locked.stderrText;

    declare("v2");
    auto moved = runScrap({ "build", "--locked" }, { realCompiler() }, app, BuildTimeout);
    EXPECT_EQ(moved.exitCode, 1);
    EXPECT_NE(moved.stderrText.find("at tag 'v2': scrap.lock does not fix it"), std::string::npos) << moved.stderrText;

    writeFile("app/scrap.toml", AppManifest);
    auto removed = runScrap({ "build", "--locked" }, { realCompiler() }, app, BuildTimeout);
    EXPECT_EQ(removed.exitCode, 1);
    EXPECT_NE(removed.stderrText.find("note: it holds 'mylib', which the project no longer has\n"), std::string::npos) << removed.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);
}

/**
 * With --offline, a build, a run and a check stop before compiling while a
 * dependency has to be fetched. Once the store holds it, they go on, as does
 * another project that names the same commit, though the repository is gone.
 */
TEST_F(CliE2ETest, StopsWhenADependencyHasToBeFetchedOffline)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string commit = commitMylib(mylib, "42");
    const std::string dependency = "mylib = { git = \"" + mylib.url() + "\", rev = \"" + commit + "\" }\n";
    for (const std::string project : { "app", "other" }) {
        writeFile(project + "/scrap.toml", std::string{ AppManifest } + dependency);
        writeFile(project + "/src/main.cpp", MylibUser);
    }
    const std::filesystem::path app = _root / "app";

    for (const std::string command : { "build", "run", "check" }) {
        auto stopped = runScrap({ command, "--offline" }, { realCompiler() }, app, BuildTimeout);

        ASSERT_TRUE(stopped.exitedNormally) << stopped.stderrText;
        EXPECT_NE(stopped.exitCode, 0) << command;
        EXPECT_NE(stopped.stderrText.find(": it is not kept on this machine, and --offline forbids using the network\n"), std::string::npos) << command << stopped.stderrText;
    }
    EXPECT_FALSE(std::filesystem::exists(app / "build"));

    ASSERT_EQ(runScrap({ "build" }, { realCompiler() }, app, BuildTimeout).exitCode, 0);
    std::filesystem::rename(_root / "mylib.git", _root / "moved.git");
    for (const std::string project : { "app", "other" }) {
        auto ran = runScrap({ "run", "--offline" }, { realCompiler() }, _root / project, BuildTimeout);

        ASSERT_TRUE(ran.exitedNormally) << ran.stderrText;
        EXPECT_EQ(ran.exitCode, 0) << project << ran.stderrText;
    }
}

/**
 * A fetch puts the dependencies in the store, fixes them in scrap.lock and
 * builds nothing. Builds of that project and of another with the same
 * dependency then need no network.
 */
TEST_F(CliE2ETest, FetchesDependenciesWithoutBuilding)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string commit = commitMylib(mylib, "42");
    const std::string lockfile = "version = 1\n" + lockedGit("mylib", mylib, commit, "branch = 'main'");
    for (const std::string project : { "app", "other" }) {
        writeFile(project + "/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", branch = \"main\" }\n");
        writeFile(project + "/scrap.lock", lockfile);
        writeFile(project + "/src/main.cpp", MylibUser);
    }
    const std::filesystem::path app = _root / "app";
    ASSERT_EQ(runScrap({ "build", "--offline" }, { realCompiler() }, app, BuildTimeout).exitCode, 1);

    auto fetched = runScrap({ "fetch", "--locked" }, {}, app / "src", BuildTimeout);

    ASSERT_TRUE(fetched.exitedNormally) << fetched.stderrText;
    EXPECT_EQ(fetched.exitCode, 0);
    EXPECT_TRUE(fetched.stdoutText.empty()) << fetched.stdoutText;
    EXPECT_EQ(fetched.stderrText, "1 dependency is fetched and kept on this machine\n");
    EXPECT_TRUE(std::filesystem::is_directory(_root / "sources" / "git" / commit));
    EXPECT_FALSE(std::filesystem::exists(app / "build"));
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);
    std::filesystem::rename(_root / "mylib.git", _root / "moved.git");
    for (const std::string project : { "app", "other" }) {
        auto ran = runScrap({ "run", "--offline" }, { realCompiler() }, _root / project, BuildTimeout);

        ASSERT_TRUE(ran.exitedNormally) << ran.stderrText;
        EXPECT_EQ(ran.exitCode, 0) << project << ran.stderrText;
    }
}

/**
 * A fetch that installs the fixed toolchain still tells how many dependencies
 * it fetched.
 */
TEST_F(CliE2ETest, TellsTheFetchedDependenciesBesideAnInstalledToolchain)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    commitMylib(mylib, "42");
    const std::string ingot = compilerIngot();
    const ToolchainServer server("gcc", { { .version = "15.2.0", .ingot = ingot } });
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", branch = \"main\" }\n\n[toolchain]\nname = \"gcc@15\"\n");
    writeFile("app/scrap.lock", lockOf("gcc@15.2.0", "sha256:" + sha256Of(ingot)));

    auto fetched = runScrap({ "fetch" }, { server.indexVariable() }, _root / "app", BuildTimeout);

    EXPECT_EQ(fetched.exitCode, 0) << fetched.stderrText;
    EXPECT_NE(fetched.stderrText.find("Installed 'gcc@15.2.0' at '"), std::string::npos) << fetched.stderrText;
    EXPECT_TRUE(fetched.stderrText.ends_with("1 dependency is fetched and kept on this machine\n")) << fetched.stderrText;
}

/**
 * A fetch adds to scrap.lock what it does not fix, as a build does, and with
 * --locked fails instead.
 */
TEST_F(CliE2ETest, FetchesDependenciesTheLockfileDoesNotFix)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string commit = commitMylib(mylib, "42");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", branch = \"main\" }\n");
    const std::filesystem::path app = _root / "app";

    auto locked = runScrap({ "dependency", "fetch", "--locked" }, {}, app, BuildTimeout);

    ASSERT_TRUE(locked.exitedNormally) << locked.stderrText;
    EXPECT_EQ(locked.exitCode, 1);
    EXPECT_NE(locked.stderrText.find("scrap.lock does not fix it, and --locked forbids updating that file\n"), std::string::npos) << locked.stderrText;
    EXPECT_FALSE(std::filesystem::exists(app / "scrap.lock"));

    auto fetched = runScrap({ "dependency", "fetch" }, {}, app, BuildTimeout);

    ASSERT_TRUE(fetched.exitedNormally) << fetched.stderrText;
    EXPECT_EQ(fetched.exitCode, 0) << fetched.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n" + lockedGit("mylib", mylib, commit, "branch = 'main'"));
}

/**
 * A project without dependencies from git or a URL has nothing to fetch,
 * and a directory outside any project is an error.
 */
TEST_F(CliE2ETest, FetchesNothingWithoutFetchedDependencies)
{
    writeFile("app/scrap.toml", AppManifest);

    auto nothing = runScrap({ "dependency", "fetch" }, {}, _root / "app");
    auto outside = runScrap({ "dependency", "fetch" }, {}, _root);

    EXPECT_EQ(nothing.exitCode, 0);
    EXPECT_EQ(nothing.stderrText, "Nothing to fetch: the project has no dependency from git or a URL\n");
    EXPECT_EQ(outside.exitCode, 1);
    EXPECT_NE(outside.stderrText.find("error: "), std::string::npos) << outside.stderrText;
}

/**
 * A build keeps to the commits scrap.lock fixes. An update moves the named
 * dependency to the commit its branch is at now, also when only a dependency
 * asks for it, and one without names moves them all, a tag included.
 */
TEST_F(CliE2ETest, UpdatesGitDependenciesToTheirCommitsNow)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository core{ _root / "core.git" };
    const auto commitCore = [&core](const std::string& value) {
        core.write("include/core/value.h", "#define CORE_VALUE " + value + "\n");
        return core.commit();
    };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string usesCore = "[dependencies.core]\ngit = \"" + core.url() + "\"\nbranch = \"main\"\n[dependencies.core.lib.public]\ninclude-dirs = [\"include\"]\n";
    const scrap::TestSupport::GitTestRepository tagged{ _root / "tagged.git" };
    const auto commitTagged = [&tagged](const std::string& value) {
        tagged.write("include/tagged/value.h", "#define TAGGED_VALUE " + value + "\n");
        std::string commit = tagged.commit();
        tagged.git("tag -f v1");
        return commit;
    };
    const auto lockfileOf = [&](const std::string& coreCommit, const std::string& mylibCommit, const std::string& taggedCommit) {
        return "version = 1\n" + lockedGit("core", core, coreCommit, "branch = 'main'") + lockedGit("mylib", mylib, mylibCommit, "branch = 'main'") + lockedGit("tagged", tagged, taggedCommit, "tag = 'v1'");
    };
    const std::string core1 = commitCore("1");
    const std::string mylib1 = commitMylib(mylib, "0", usesCore);
    const std::string tagged1 = commitTagged("1");
    writeFile("app/scrap.toml",
              std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", branch = \"main\" }\n[dependencies.tagged]\ngit = \"" + tagged.url() + "\"\ntag = \"v1\"\n[dependencies.tagged.lib.public]\ninclude-dirs = [\"include\"]\n");
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";
    ASSERT_EQ(runScrap({ "build" }, { realCompiler() }, app, BuildTimeout).exitCode, 0);
    const std::string core2 = commitCore("2");
    const std::string mylib2 = commitMylib(mylib, "42", usesCore);
    const std::string tagged2 = commitTagged("2");

    auto built = runScrap({ "build" }, { realCompiler() }, app, BuildTimeout);

    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), lockfileOf(core1, mylib1, tagged1));

    const auto line = [](const std::string& name, const std::string& from, const std::string& to) {
        return "Updated '" + name + "' from " + from.substr(0, 12) + " to " + to.substr(0, 12) + "\n";
    };
    auto one = runScrap({ "update", "mylib" }, {}, app, BuildTimeout);

    ASSERT_TRUE(one.exitedNormally) << one.stderrText;
    EXPECT_EQ(one.exitCode, 0);
    EXPECT_TRUE(one.stdoutText.empty()) << one.stdoutText;
    EXPECT_EQ(one.stderrText, line("mylib", mylib1, mylib2));
    EXPECT_EQ(readFile("app/scrap.lock"), lockfileOf(core1, mylib2, tagged1));
    auto ran = runScrap({ "run", "--locked", "--offline" }, { realCompiler() }, app, BuildTimeout);
    EXPECT_EQ(ran.exitCode, 0) << ran.stderrText;

    auto indirect = runScrap({ "dependency", "update", "core" }, {}, app, BuildTimeout);

    EXPECT_EQ(indirect.exitCode, 0);
    EXPECT_EQ(indirect.stderrText, line("core", core1, core2));
    EXPECT_EQ(readFile("app/scrap.lock"), lockfileOf(core2, mylib2, tagged1));

    const std::string core3 = commitCore("3");
    auto all = runScrap({ "dependency", "update" }, {}, app, BuildTimeout);

    EXPECT_EQ(all.exitCode, 0);
    EXPECT_EQ(all.stderrText, line("core", core2, core3) + line("tagged", tagged1, tagged2));
    EXPECT_EQ(readFile("app/scrap.lock"), lockfileOf(core3, mylib2, tagged2));

    auto again = runScrap({ "dependency", "update" }, {}, app, BuildTimeout);

    EXPECT_EQ(again.exitCode, 0);
    EXPECT_EQ(again.stderrText, "Nothing to update: scrap.lock is up to date\n");
}

/**
 * When the repositories of two dependencies have lost the commits scrap.lock
 * fixes, following the hints leads to an update of both.
 */
TEST_F(CliE2ETest, LeadsToAnUpdateOfEveryDependencyWhoseCommitIsLost)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const std::string lost(40, '1');
    std::string manifest{ AppManifest };
    std::string lockfile = "version = 1\n";
    for (const std::string name : { "a", "b" }) {
        const scrap::TestSupport::GitTestRepository repository{ _root / (name + ".git") };
        repository.write("include/" + name + ".h", "#define VALUE 1\n");
        repository.commit();
        manifest += "[dependencies." + name + "]\ngit = \"" + repository.url() + "\"\nbranch = \"main\"\n[dependencies." + name + ".lib.public]\ninclude-dirs = [\"include\"]\n";
        lockfile += lockedGit(name, repository, lost, "branch = 'main'");
    }
    writeFile("app/scrap.toml", manifest);
    writeFile("app/scrap.lock", lockfile);
    const std::filesystem::path app = _root / "app";

    auto fetched = runScrap({ "fetch" }, {}, app, BuildTimeout);
    auto one = runScrap({ "update", "a" }, {}, app, BuildTimeout);
    auto both = runScrap({ "update", "a", "b" }, {}, app, BuildTimeout);

    EXPECT_EQ(fetched.exitCode, 1);
    EXPECT_NE(fetched.stderrText.find("run 'scrap update a'\n"), std::string::npos) << fetched.stderrText;
    EXPECT_EQ(one.exitCode, 1);
    EXPECT_NE(one.stderrText.find("run 'scrap update a b'\n"), std::string::npos) << one.stderrText;
    EXPECT_EQ(both.exitCode, 0) << both.stderrText;
}

/**
 * Without a scrap.lock there is no commit for an update to keep the others
 * at, so one of a single dependency fixes them all and tells each. A fetch
 * then counts them.
 */
TEST_F(CliE2ETest, FixesEveryDependencyWhenUpdatingOneWithoutALockfile)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string mylibCommit = commitMylib(mylib, "42");
    const scrap::TestSupport::GitTestRepository headers{ _root / "headers.git" };
    headers.write("include/headers/value.h", "#define HEADERS_VALUE 1\n");
    const std::string headersCommit = headers.commit();
    writeFile("app/scrap.toml",
              std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", branch = \"main\" }\n[dependencies.headers]\ngit = \"" + headers.url() + "\"\nbranch = \"main\"\n[dependencies.headers.lib.public]\ninclude-dirs = [\"include\"]\n");
    const std::filesystem::path app = _root / "app";

    auto updated = runScrap({ "update", "mylib" }, {}, app, BuildTimeout);

    ASSERT_TRUE(updated.exitedNormally) << updated.stderrText;
    EXPECT_EQ(updated.exitCode, 0);
    EXPECT_EQ(updated.stderrText, "Added 'headers' at " + headersCommit.substr(0, 12) + "\nAdded 'mylib' at " + mylibCommit.substr(0, 12) + "\n");
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n" + lockedGit("headers", headers, headersCommit, "branch = 'main'") + lockedGit("mylib", mylib, mylibCommit, "branch = 'main'"));

    auto fetched = runScrap({ "fetch", "--locked" }, {}, app, BuildTimeout);

    EXPECT_EQ(fetched.exitCode, 0);
    EXPECT_EQ(fetched.stderrText, "2 dependencies are fetched and kept on this machine\n");
}

/**
 * An update that cannot be done in full, for a name it does not know or a
 * repository it cannot reach, leaves scrap.lock as it is.
 */
TEST_F(CliE2ETest, LeavesTheLockfileWhenAnUpdateFails)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    commitMylib(mylib, "1");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", branch = \"main\" }\n");
    const std::filesystem::path app = _root / "app";
    ASSERT_EQ(runScrap({ "dependency", "fetch" }, {}, app, BuildTimeout).exitCode, 0);
    const std::string lockfile = readFile("app/scrap.lock");
    commitMylib(mylib, "2");

    auto unknown = runScrap({ "dependency", "update", "mylib", "nosuch" }, {}, app, BuildTimeout);

    ASSERT_TRUE(unknown.exitedNormally) << unknown.stderrText;
    EXPECT_EQ(unknown.exitCode, 1);
    EXPECT_EQ(unknown.stderrText, "error: the project has no dependency 'nosuch'\nhint: name one that scrap.lock holds, or none to update every git dependency\n");
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);

    std::filesystem::rename(_root / "mylib.git", _root / "moved.git");
    auto unreachable = runScrap({ "dependency", "update" }, {}, app, BuildTimeout);

    ASSERT_TRUE(unreachable.exitedNormally) << unreachable.stderrText;
    EXPECT_EQ(unreachable.exitCode, 1);
    EXPECT_NE(unreachable.stderrText.find("error: cannot fetch the dependency 'mylib'"), std::string::npos) << unreachable.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);
}

namespace {

/// A manifest with comments and spacing of its own, and one dependency.
constexpr std::string_view CommentedManifest = "# the app\n[package]\nname    = \"app\" # short\nversion = \"0.1.0\"\n\n"
                                               "[dependencies]\n# one that is here already\nlocal = { path = '../local' }\n\n# how to format\n[format]\nstyle = \"file\"\n";

/**
 * CommentedManifest with @p line after its last dependency.
 */
std::string withLine(const std::string& line)
{
    std::string text{ CommentedManifest };
    const std::string last = "local = { path = '../local' }\n";
    text.insert(text.find(last) + last.size(), line);
    return text;
}

/// The manifest of the project local.
constexpr std::string_view LocalManifest = "[package]\nname = \"local\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"local\"\n";

/// How scrap.lock holds the project local.
constexpr std::string_view LockedLocal = "\n[[dependency]]\nname = 'local'\npath = '../local'\n";

}  // namespace

/**
 * An addition writes one line to scrap.toml and fixes the dependency in
 * scrap.lock: the commit of a git repository, and the SHA-256 of an archive in
 * both files, with no warning that it is missing. What is added builds.
 */
TEST_F(CliE2ETest, AddsDependenciesToTheManifest)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string commit = commitMylib(mylib, "42");
    const std::string archive = scrap::TestSupport::storedGz(tarBelow("arch-1", { { "scrap.toml", "[package]\nname = \"arch\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"arch\"\n" }, { "src/arch.cpp", "int arch() { return 0; }\n" } }));
    scrap::TestSupport::HttpTestServer server({ { "/arch.tar.gz", scrap::TestSupport::answerWith(archive) } });
    const std::string url = server.url("/arch.tar.gz");
    writeFile("local/scrap.toml", LocalManifest);
    writeFile("local/src/local.cpp", "int local() { return 0; }\n");
    writeFile("app/scrap.toml", CommentedManifest);
    writeFile("app/src/main.cpp", MylibUser);
    const std::filesystem::path app = _root / "app";

    auto git = runScrap({ "add", "mylib", "--git", mylib.url(), "--branch", "main" }, {}, app, BuildTimeout);

    ASSERT_TRUE(git.exitedNormally) << git.stderrText;
    EXPECT_EQ(git.exitCode, 0);
    EXPECT_TRUE(git.stdoutText.empty()) << git.stdoutText;
    EXPECT_EQ(git.stderrText, "Added 'local'\nAdded 'mylib' at " + commit.substr(0, 12) + "\n");
    const std::string mylibLine = "mylib = { git = \"" + mylib.url() + "\", branch = \"main\" }\n";
    EXPECT_EQ(readFile("app/scrap.toml"), withLine(mylibLine));
    const std::string lockedMylib = lockedGit("mylib", mylib, commit, "branch = 'main'");
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n" + std::string{ LockedLocal } + lockedMylib);

    commitMylib(mylib, "1");
    auto fetched = runScrap({ "dependency", "add", "arch", "--url", url }, {}, app, BuildTimeout);

    ASSERT_TRUE(fetched.exitedNormally) << fetched.stderrText;
    EXPECT_EQ(fetched.exitCode, 0);
    EXPECT_EQ(fetched.stderrText, "Added 'arch'\n");
    EXPECT_EQ(readFile("app/scrap.toml"), withLine(mylibLine + "arch = { url = \"" + url + "\", sha256 = \"" + sha256Of(archive) + "\" }\n"));
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n\n[[dependency]]\nhash = 'sha256:" + sha256Of(archive) + "'\nname = 'arch'\nurl = '" + url + "'\n" + std::string{ LockedLocal } + lockedMylib);
    auto ran = runScrap({ "run", "--locked", "--offline" }, { realCompiler() }, app, BuildTimeout);
    EXPECT_EQ(ran.exitCode, 0) << ran.stderrText;
}

/**
 * A dependency that another one brought into scrap.lock keeps the commit it
 * has there when the project declares it too.
 */
TEST_F(CliE2ETest, AddsADependencyOfAnotherAtItsCommit)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository core{ _root / "core.git" };
    core.write("scrap.toml", "[package]\nname = \"core\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"core\"\n");
    core.write("src/core.cpp", "int core() { return 0; }\n");
    core.commit();
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    commitMylib(mylib, "42", "[dependencies]\ncore = { git = \"" + core.url() + "\", branch = \"main\" }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\" }\n");
    const std::filesystem::path app = _root / "app";
    ASSERT_EQ(runScrap({ "fetch" }, {}, app, BuildTimeout).exitCode, 0);
    const std::string lockfile = readFile("app/scrap.lock");
    core.write("src/core.cpp", "int core() { return 1; }\n");
    core.commit();

    auto added = runScrap({ "add", "core", "--git", core.url(), "--branch", "main" }, {}, app, BuildTimeout);

    ASSERT_TRUE(added.exitedNormally) << added.stderrText;
    EXPECT_EQ(added.exitCode, 0);
    EXPECT_EQ(added.stderrText, "Added 'core'\n");
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);
}

/**
 * The commands on dependencies leave the toolchain of scrap.lock as it is, the
 * removal of the last dependency too. The toolchain is installed, so the fetch
 * installs nothing.
 */
TEST_F(CliE2ETest, KeepsTheLockedToolchainWhenDependenciesChange)
{
    installWorkingToolchain("gcc", "15.2.0");
    const std::string toolchain = lockOf("gcc@15.2.0", DigestOfInstalled);
    writeFile("local/scrap.toml", LocalManifest);
    writeFile("app/scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[toolchain]\nname = \"gcc@15\"\n");
    writeFile("app/scrap.lock", toolchain);
    const std::filesystem::path app = _root / "app";

    for (const std::vector<std::string>& command : std::vector<std::vector<std::string>>{ { "add", "local", "--path", "../local" }, { "fetch", "--locked" }, { "update" } }) {
        auto kept = runScrap(command, {}, app);
        ASSERT_EQ(kept.exitCode, 0) << kept.stderrText;
        EXPECT_EQ(readFile("app/scrap.lock"), toolchain + std::string{ LockedLocal }) << command.front();
    }

    auto removed = runScrap({ "remove", "local" }, {}, app);
    ASSERT_EQ(removed.exitCode, 0) << removed.stderrText;
    EXPECT_EQ(readFile("app/scrap.lock"), toolchain);
}

/**
 * A path is taken from where it was typed and written from the project root.
 */
TEST_F(CliE2ETest, AddsAPathFromWhereItIsTyped)
{
    writeFile("local/scrap.toml", LocalManifest);
    writeFile("local/src/local.cpp", "int local() { return 0; }\n");
    writeFile("app/scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n");
    writeFile("app/src/main.cpp", "int main() {}\n");

    auto added = runScrap({ "add", "local", "--path", "../../local", "--public" }, {}, _root / "app" / "src");

    ASSERT_TRUE(added.exitedNormally) << added.stderrText;
    EXPECT_EQ(added.exitCode, 0) << added.stderrText;
    EXPECT_EQ(readFile("app/scrap.toml"), "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[dependencies]\nlocal = { path = \"../local\", public = true }\n");
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n" + std::string{ LockedLocal });
}

/**
 * A dependency that nothing says how to build is added as a table, with a
 * warning that tells what to write below it, and builds once that is there.
 */
TEST_F(CliE2ETest, AddsADependencyWhoseBuildIsYetToBeDefined)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository plain{ _root / "plain.git" };
    plain.write("plain.cpp", "int plain() { return 0; }\n");
    const std::string commit = plain.commit();
    writeFile("app/scrap.toml", "[package]\nname = \"app\"\nversion = \"0.1.0\"\n");
    writeFile("app/src/main.cpp", "int plain();\nint main() { return plain(); }\n");
    const std::filesystem::path app = _root / "app";

    auto added = runScrap({ "add", "plain", "--git", plain.url() }, {}, app, BuildTimeout);

    ASSERT_TRUE(added.exitedNormally) << added.stderrText;
    EXPECT_EQ(added.exitCode, 0);
    EXPECT_NE(added.stderrText.find("Added 'plain' at " + commit.substr(0, 12) + "\nwarning: nothing says how to build the dependency 'plain': it has no scrap.toml or CMakeLists.txt\nnote: its files are at '"), std::string::npos) << added.stderrText;
    EXPECT_NE(added.stderrText.find("hint: list its sources as src in [dependencies.plain.lib] of scrap.toml"), std::string::npos) << added.stderrText;
    const std::string manifest = readFile("app/scrap.toml");
    EXPECT_EQ(manifest, "[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n[dependencies.plain]\ngit = \"" + plain.url() + "\"\n");
    EXPECT_NE(readFile("app/scrap.lock").find("commit = '" + commit + "'"), std::string::npos) << readFile("app/scrap.lock");

    const std::string lockfile = readFile("app/scrap.lock");
    writeFile("other/other.cpp", "int other() { return 0; }\n");
    auto next = runScrap({ "add", "other", "--path", "../other" }, {}, app, BuildTimeout);

    EXPECT_EQ(next.exitCode, 0);
    EXPECT_TRUE(next.stderrText.starts_with("Added 'other'\nwarning: nothing says how to build the dependency 'other'")) << next.stderrText;
    EXPECT_EQ(next.stderrText.find("'plain'"), std::string::npos) << next.stderrText;
    EXPECT_EQ(readFile("app/scrap.toml"), manifest + "\n[dependencies.other]\npath = \"../other\"\n");

    auto removed = runScrap({ "remove", "other" }, {}, app, BuildTimeout);

    EXPECT_EQ(removed.exitCode, 0);
    EXPECT_EQ(removed.stderrText, "Removed 'other'\n");
    EXPECT_EQ(readFile("app/scrap.toml"), manifest);
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);

    writeFile("app/scrap.toml", manifest + "\n[dependencies.plain.lib]\nsrc = [\"plain.cpp\"]\n");
    auto ran = runScrap({ "run", "--locked", "--offline" }, { realCompiler() }, app, BuildTimeout);

    EXPECT_EQ(ran.exitCode, 0) << ran.stderrText;
}

/**
 * A dependency that another one gives a definition is not added without it,
 * and the way to add it is told.
 */
TEST_F(CliE2ETest, TellsHowToAddADependencyBuiltByAnother)
{
    writeFile("plain/plain.cpp", "int plain() { return 0; }\n");
    writeFile("local/scrap.toml", std::string{ LocalManifest } + "\n[dependencies.plain]\npath = \"../plain\"\n\n[dependencies.plain.lib]\nsrc = [\"plain.cpp\"]\n");
    writeFile("local/src/local.cpp", "int local() { return 0; }\n");
    writeFile("app/scrap.toml", CommentedManifest);
    const std::filesystem::path app = _root / "app";

    auto failed = runScrap({ "add", "plain", "--path", "../plain" }, {}, app);

    EXPECT_EQ(failed.exitCode, 1);
    EXPECT_TRUE(failed.stderrText.starts_with("error: two declarations build the dependency 'plain' differently: ")) << failed.stderrText;
    EXPECT_TRUE(failed.stderrText.ends_with("\nnote: this command writes no such keys; declare 'plain' in scrap.toml by hand to give them\n")) << failed.stderrText;
    EXPECT_EQ(readFile("app/scrap.toml"), CommentedManifest);
}

/**
 * A removal takes out the line and the tables of a dependency, and from
 * scrap.lock what no other dependency uses. A comment above it stays and is
 * told, and the commits of the others stay.
 */
TEST_F(CliE2ETest, RemovesDependenciesFromTheManifest)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository core{ _root / "core.git" };
    core.write("scrap.toml", "[package]\nname = \"core\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"core\"\n");
    core.write("src/core.cpp", "int core() { return 0; }\n");
    core.commit();
    const std::string usesCore = "[dependencies.core]\ngit = \"" + core.url() + "\" # below\n";
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    const std::string commit = commitMylib(mylib, "42", usesCore);
    writeFile("local/scrap.toml", LocalManifest);
    writeFile("local/src/local.cpp", "int local() { return 0; }\n");
    const std::string mylibLine = "# for the answer\nmylib = { git = \"" + mylib.url() + "\" } # 42\n";
    writeFile("app/scrap.toml", withLine(mylibLine) + "\n# the core of it\n" + usesCore);
    writeFile("app/src/main.cpp", "int main() {}\n");
    const std::filesystem::path app = _root / "app";
    auto fetched = runScrap({ "fetch" }, {}, app, BuildTimeout);
    ASSERT_EQ(fetched.exitCode, 0) << fetched.stderrText;
    const std::string lockfile = readFile("app/scrap.lock");
    commitMylib(mylib, "1", usesCore);

    auto used = runScrap({ "dependency", "remove", "core" }, {}, app, BuildTimeout);

    ASSERT_TRUE(used.exitedNormally) << used.stderrText;
    EXPECT_EQ(used.exitCode, 0);
    EXPECT_TRUE(used.stdoutText.empty()) << used.stdoutText;
    EXPECT_EQ(used.stderrText, "Removed 'core' from scrap.toml; another dependency still uses it\nnote: the comment next to it is kept, at scrap.toml:16; remove it if it is about 'core' alone\n");
    EXPECT_EQ(readFile("app/scrap.toml"), withLine(mylibLine) + "\n# the core of it\n");
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);

    auto indirect = runScrap({ "remove", "core" }, {}, app, BuildTimeout);

    EXPECT_EQ(indirect.exitCode, 1);
    EXPECT_EQ(indirect.stderrText, "error: scrap.toml has no dependency 'core'\nhint: it is a dependency of another one; remove that one, which takes it along\n");

    auto removed = runScrap({ "remove", "mylib" }, {}, app / "src", BuildTimeout);

    ASSERT_TRUE(removed.exitedNormally) << removed.stderrText;
    EXPECT_EQ(removed.exitCode, 0);
    EXPECT_EQ(removed.stderrText, "Removed 'core'\nRemoved 'mylib'\nnote: the comment next to it is kept, at scrap.toml:9; remove it if it is about 'mylib' alone\n");
    EXPECT_EQ(readFile("app/scrap.toml"), withLine("# for the answer\n") + "\n# the core of it\n");
    EXPECT_EQ(readFile("app/scrap.lock"), "version = 1\n" + std::string{ LockedLocal });

    auto last = runScrap({ "remove", "local" }, {}, app, BuildTimeout);

    EXPECT_EQ(last.exitCode, 0);
    EXPECT_FALSE(std::filesystem::exists(app / "scrap.lock"));
    EXPECT_EQ(runScrap({ "build" }, { realCompiler() }, app, BuildTimeout).exitCode, 0);
}

/**
 * A removal that fails, for a name the manifest does not declare or another
 * dependency that cannot be read, leaves both files as they were.
 */
TEST_F(CliE2ETest, LeavesBothFilesWhenARemovalFails)
{
    writeFile("local/scrap.toml", LocalManifest);
    writeFile("local/src/local.cpp", "int local() { return 0; }\n");
    writeFile("app/scrap.toml", CommentedManifest);
    const std::filesystem::path app = _root / "app";
    ASSERT_EQ(runScrap({ "fetch" }, {}, app).exitCode, 0);
    const std::string lockfile = readFile("app/scrap.lock");

    auto unknown = runScrap({ "remove", "nosuch" }, {}, app);

    EXPECT_EQ(unknown.exitCode, 1);
    EXPECT_EQ(unknown.stderrText, "error: scrap.toml has no dependency 'nosuch'\nhint: name one that [dependencies] declares\n");
    EXPECT_EQ(readFile("app/scrap.toml"), CommentedManifest);

    const std::string broken = withLine("gone = { path = '../gone' }\n");
    writeFile("app/scrap.toml", broken);
    auto failed = runScrap({ "remove", "local" }, {}, app);

    EXPECT_EQ(failed.exitCode, 1);
    EXPECT_TRUE(failed.stderrText.starts_with("error: cannot read the dependency 'gone' of 'app'")) << failed.stderrText;
    EXPECT_EQ(readFile("app/scrap.toml"), broken);
    EXPECT_EQ(readFile("app/scrap.lock"), lockfile);

    auto mended = runScrap({ "remove", "gone" }, {}, app);

    EXPECT_EQ(mended.exitCode, 0);
    EXPECT_EQ(mended.stderrText, "Removed 'gone'\n");
    EXPECT_EQ(readFile("app/scrap.toml"), CommentedManifest);
}

/**
 * An addition that fails leaves both files as they were: for a name already
 * there, a source that cannot be fetched, one that cannot be declared, and a
 * dependency of the one added that cannot be read.
 */
TEST_F(CliE2ETest, LeavesBothFilesWhenAnAdditionFails)
{
    const scrap::TestSupport::GitTestSettings settings{ _root };
    writeFile("local/scrap.toml", LocalManifest);
    writeFile("broken/scrap.toml", "[package]\nname = \"broken\"\nversion = \"0.1.0\"\n\n[[lib]]\nname = \"broken\"\n\n[dependencies]\ngone = { path = \"../gone\" }\n");
    writeFile("app/scrap.toml", CommentedManifest);
    writeFile("app/src/main.cpp", "int main() {}\n");
    const std::filesystem::path app = _root / "app";
    ASSERT_EQ(runScrap({ "fetch" }, {}, app).exitCode, 0);
    const std::string lockfile = readFile("app/scrap.lock");
    const std::vector<std::pair<std::vector<std::string>, std::string>> failures{
        { { "local", "--path", "../other" }, "error: the project already has a dependency 'local'\nhint: to take it from another place, change it in scrap.toml\n" },
        { { "gone", "--git", "file://" + (_root / "gone.git").string() }, "error: cannot fetch the dependency 'gone' of 'app' from 'file://" },
        { { "gone", "--git", "../gone.git" }, "error: cannot add the dependency 'gone': dependencies.gone.git must be the URL of a repository" },
        { { "", "--path", "../other" }, "error: cannot add the dependency '': dependencies must not hold an empty name\n" },
        { { "broken", "--path", "../broken" }, "error: cannot read the dependency 'gone' of 'broken' at '../gone'" },
    };

    for (const auto& [arguments, report] : failures) {
        std::vector<std::string> command{ "add" };
        command.insert(command.end(), arguments.begin(), arguments.end());
        auto failed = runScrap(command, {}, app, BuildTimeout);

        ASSERT_TRUE(failed.exitedNormally) << failed.stderrText;
        EXPECT_EQ(failed.exitCode, 1) << report;
        EXPECT_TRUE(failed.stderrText.starts_with(report)) << failed.stderrText;
        EXPECT_EQ(readFile("app/scrap.toml"), CommentedManifest) << report;
        EXPECT_EQ(readFile("app/scrap.lock"), lockfile) << report;
    }

    const std::string broken = withLine("gone = { path = '../gone' }\n");
    writeFile("app/scrap.toml", broken);
    auto another = runScrap({ "add", "other", "--path", "../other" }, {}, app);
    EXPECT_EQ(another.exitCode, 1);
    EXPECT_TRUE(another.stderrText.starts_with("error: cannot read the dependency 'gone' of 'app'")) << another.stderrText;
    EXPECT_EQ(readFile("app/scrap.toml"), broken);

    auto unnamed = runScrap({ "add", "x" }, {}, app);
    EXPECT_EQ(unnamed.exitCode, 2) << unnamed.stderrText;
    writeFile("app/scrap.toml", "dependencies = { local = { path = '../local' } }\n[package]\nname = 'app'\nversion = '0.1.0'\n");
    auto inlined = runScrap({ "add", "other", "--path", "../other" }, {}, app);
    EXPECT_EQ(inlined.exitCode, 1);
    EXPECT_TRUE(inlined.stderrText.starts_with("error: cannot edit the dependencies in scrap.toml")) << inlined.stderrText;
}

namespace {

/// A CMake project that installs the static library mine from its target
/// mylib, whose debug library has another name.
constexpr std::string_view MylibCmakeLists = "cmake_minimum_required(VERSION 3.15)\n"
                                             "project(mylib)\n"
                                             "add_library(mylib src/answer.cpp)\n"
                                             "target_include_directories(mylib PRIVATE include)\n"
                                             "set_target_properties(mylib PROPERTIES OUTPUT_NAME mine DEBUG_POSTFIX d)\n"
                                             "install(TARGETS mylib ARCHIVE DESTINATION lib)\n"
                                             "install(DIRECTORY include/ DESTINATION include)\n";

/// An entry point that returns 0 when it gets the answer of mylib.
constexpr std::string_view CmakeMylibUser = "#include <mylib/answer.h>\n"
                                            "int main() { return mylib::answer() == 42 ? 0 : 1; }\n";

/**
 * The PATH entry with @p first before CMake and what it builds with, or
 * nothing when this test runs without CMake.
 */
std::optional<std::string> pathWithCmake(const std::filesystem::path& first)
{
    return toolDirectory("cmake").transform([&first](const std::filesystem::path& cmake) {
        return "PATH=" + first.string() + ":" + cmake.string() + ":/usr/bin:/bin";
    });
}

/**
 * Give @p directory a link to each program of @p names on the PATH this test
 * runs with, so nothing else is found there, and return whether all are.
 */
bool linkTools(const std::filesystem::path& directory, const std::vector<std::string>& names)
{
    return std::ranges::all_of(names, [&directory](const std::string& name) {
        const auto found = toolDirectory(name);
        std::error_code ec;
        if (found.has_value()) {
            std::filesystem::create_symlink(*found / name, directory / name, ec);
        }
        return found.has_value() && ! ec;
    });
}

}  // namespace

/**
 * A directory with a CMakeLists.txt is built with CMake and linked by the
 * name of its target, and a change to its sources builds it again. The
 * version of CMake is recorded with the environment of the build.
 */
TEST_F(CliE2ETest, BuildsAPathDependencyWithCmake)
{
    const auto path = pathWithCmake(_root / "bin");
    if (! path.has_value()) {
        GTEST_SKIP() << "no cmake on PATH";
    }
    writeFile("mylib/CMakeLists.txt", MylibCmakeLists);
    writeFile("mylib/include/mylib/answer.h", "namespace mylib { int answer(); }\n");
    writeFile("mylib/src/answer.cpp", "#include <mylib/answer.h>\nint mylib::answer() { return 42; }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\", libs = [\"mylib\"] }\n");
    writeFile("app/src/main.cpp", CmakeMylibUser);
    const std::filesystem::path app = _root / "app";

    auto first = runScrap({ "run" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(first.exitedNormally) << first.stderrText;
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;
    EXPECT_NE(first.stderrText.find("    Building mylib with CMake\n"), std::string::npos) << first.stderrText;
    EXPECT_TRUE(std::filesystem::is_regular_file(app / "build" / "debug" / "deps" / "mylib" / "install" / "lib" / "libmined.a"));
    EXPECT_NE(readFile("app/build/environment/debug.toml").find("cmake = '"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(_root / "mylib" / "build"));

    writeFile("mylib/src/answer.cpp", "#include <mylib/answer.h>\nint mylib::answer() { return 41; }\n");
    auto changed = runScrap({ "run" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(changed.exitedNormally) << changed.stderrText;
    EXPECT_EQ(changed.exitCode, 1) << changed.stderrText;
    EXPECT_EQ(changed.stderrText.find("Compiling app"), std::string::npos) << changed.stderrText;
}

/**
 * A git dependency declared to be built with CMake is built once from a copy,
 * so the store keeps the files as they were fetched.
 */
TEST_F(CliE2ETest, BuildsACopyOfAGitDependencyWithCmakeOnce)
{
    const auto path = pathWithCmake(_root / "bin");
    if (! path.has_value()) {
        GTEST_SKIP() << "no cmake on PATH";
    }
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    mylib.write("CMakeLists.txt", std::string{ MylibCmakeLists } + "file(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/written.txt \"\")\n");
    const std::string commit = commitMylib(mylib, "42");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", rev = \"" + commit + "\", build = \"cmake\", libs = [\"mylib\"] }\n");
    writeFile("app/src/main.cpp", CmakeMylibUser);
    const std::filesystem::path app = _root / "app";

    auto first = runScrap({ "run" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(first.exitedNormally) << first.stderrText;
    ASSERT_EQ(first.exitCode, 0) << first.stderrText;
    EXPECT_TRUE(std::filesystem::exists(_root / "sources" / "git" / commit / "CMakeLists.txt"));
    EXPECT_FALSE(std::filesystem::exists(_root / "sources" / "git" / commit / "written.txt"));

    auto again = runScrap({ "build" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(again.exitedNormally) << again.stderrText;
    EXPECT_EQ(again.exitCode, 0) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("Building"), std::string::npos) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("Linking"), std::string::npos) << again.stderrText;
}

/**
 * What the compiler warns of in a dependency CMake builds is kept apart and
 * counted when it is fetched, and shown for one at a path of this machine.
 */
TEST_F(CliE2ETest, TellsTheWarningsOfADependencyCmakeBuilds)
{
    const auto path = pathWithCmake(_root / "bin");
    if (! path.has_value()) {
        GTEST_SKIP() << "no cmake on PATH";
    }
    const std::string lists = std::string{ MylibCmakeLists } + "target_compile_options(mylib PRIVATE -Wall)\nset_target_properties(mylib PROPERTIES COMPILE_WARNING_AS_ERROR ON)\n";
    const std::string header = "namespace mylib { int answer(); }\n";
    const std::string source = "#include <mylib/answer.h>\nnamespace mylib { int answer() { int unused; return 42; } }\n";
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    mylib.write("CMakeLists.txt", lists);
    mylib.write("include/mylib/answer.h", header);
    mylib.write("src/answer.cpp", source);
    const std::string commit = mylib.commit();
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", rev = \"" + commit + "\", libs = [\"mylib\"] }\n");
    writeFile("app/src/main.cpp", CmakeMylibUser);
    const std::filesystem::path app = _root / "app";

    auto fetched = runScrap({ "run" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(fetched.exitedNormally) << fetched.stderrText;
    EXPECT_EQ(fetched.exitCode, 0) << fetched.stderrText;
    const std::filesystem::path warnings = std::filesystem::canonical(app) / "build" / "debug" / "deps" / "mylib" / "warnings.txt";
    EXPECT_NE(fetched.stderrText.find("warning: building the dependency 'mylib' gave 1 warning\nhint: read them in '" + warnings.string() + "'\n"), std::string::npos) << fetched.stderrText;
    EXPECT_EQ(fetched.stderrText.find("answer.cpp"), std::string::npos) << fetched.stderrText;
    EXPECT_NE(readFile("app/build/debug/deps/mylib/warnings.txt").find("answer.cpp:2:"), std::string::npos);

    auto again = runScrap({ "build" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(again.exitedNormally) << again.stderrText;
    EXPECT_EQ(again.stderrText.find("warning:"), std::string::npos) << again.stderrText;
    EXPECT_TRUE(std::filesystem::exists(warnings));

    writeFile("mylib/CMakeLists.txt", std::string{ MylibCmakeLists } + "target_compile_options(mylib PRIVATE -Wall)\n");
    writeFile("mylib/include/mylib/answer.h", header);
    writeFile("mylib/src/answer.cpp", source);
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\", libs = [\"mylib\"] }\n");
    auto local = runScrap({ "build" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(local.exitedNormally) << local.stderrText;
    EXPECT_EQ(local.exitCode, 0) << local.stderrText;
    EXPECT_NE(local.stderrText.find("answer.cpp:2:"), std::string::npos) << local.stderrText;
}

/**
 * A dependency that gives its compiler -Werror itself stops at its warnings,
 * and builds with the cmake-args its failure tells.
 */
TEST_F(CliE2ETest, TellsTheArgumentsThatHaveWarningsStayWarnings)
{
    const auto path = pathWithCmake(_root / "bin");
    if (! path.has_value()) {
        GTEST_SKIP() << "no cmake on PATH";
    }
    const scrap::TestSupport::GitTestSettings settings{ _root };
    const scrap::TestSupport::GitTestRepository mylib{ _root / "mylib.git" };
    mylib.write("CMakeLists.txt", std::string{ MylibCmakeLists } + "target_compile_options(mylib PRIVATE -Wall -Werror)\n");
    mylib.write("include/mylib/answer.h", "namespace mylib { int answer(); }\n");
    mylib.write("src/answer.cpp", "#include <mylib/answer.h>\nnamespace mylib { int answer() { int unused; return 42; } }\n");
    const std::string commit = mylib.commit();
    const std::string declared = std::string{ AppManifest } + "mylib = { git = \"" + mylib.url() + "\", rev = \"" + commit + "\", libs = [\"mylib\"]";
    writeFile("app/scrap.toml", declared + " }\n");
    writeFile("app/src/main.cpp", CmakeMylibUser);
    const std::filesystem::path app = _root / "app";

    auto failed = runScrap({ "build" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(failed.exitedNormally) << failed.stderrText;
    EXPECT_NE(failed.exitCode, 0);
    EXPECT_NE(failed.stderrText.find("error: failed to build the dependency 'mylib' with CMake\n"), std::string::npos) << failed.stderrText;
    const std::size_t start = failed.stderrText.find("cmake-args = [");
    ASSERT_NE(start, std::string::npos) << failed.stderrText;
    const std::string arguments = failed.stderrText.substr(start, failed.stderrText.find(']', start) + 1 - start);

    writeFile("app/scrap.toml", declared + ", " + arguments + " }\n");
    auto built = runScrap({ "run" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);

    ASSERT_TRUE(built.exitedNormally) << built.stderrText;
    EXPECT_EQ(built.exitCode, 0) << built.stderrText;
    EXPECT_NE(built.stderrText.find("warning: building the dependency 'mylib' gave 1 warning\n"), std::string::npos) << built.stderrText;
}

/**
 * Without CMake on PATH a dependency that needs it is not built, and how to
 * install CMake is told.
 */
TEST_F(CliE2ETest, SaysHowToInstallCmakeForADependencyThatNeedsIt)
{
    writeFile("mylib/CMakeLists.txt", MylibCmakeLists);
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", CmakeMylibUser);

    auto result = runScrap({ "build" }, { realCompiler(), realCCompiler(), "PATH=" + (_root / "empty").string() }, _root / "app", BuildTimeout);

    ASSERT_TRUE(result.exitedNormally) << result.stderrText;
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.stderrText.find("error: cannot build the dependency 'mylib': there is no cmake command on PATH\nhint: install CMake "), std::string::npos) << result.stderrText;
    EXPECT_FALSE(std::filesystem::exists(_root / "app" / "build" / "debug" / "obj"));
}

/**
 * A check builds a dependency that CMake builds, whose headers the sources
 * read, and compiles nothing of the project. It builds none before it has
 * found clang-tidy and a source to check.
 */
TEST_F(CliE2ETest, CheckBuildsTheDependenciesCmakeBuildsBeforeItAnalyzes)
{
    const auto path = pathWithCmake(_root / "bin");
    const std::filesystem::path tools = _temp->makeDirectory("tools");
    if (! path.has_value() || ! linkTools(tools, { "cmake", "make" })) {
        GTEST_SKIP() << "no cmake or no make on PATH";
    }
    writeFile("mylib/CMakeLists.txt", MylibCmakeLists);
    writeFile("mylib/include/mylib/answer.h", "namespace mylib { int answer(); }\n");
    writeFile("mylib/src/answer.cpp", "#include <mylib/answer.h>\nint mylib::answer() { return 42; }\n");
    writeFile("app/scrap.toml", std::string{ AppManifest } + "mylib = { path = \"../mylib\" }\n");
    writeFile("app/src/main.cpp", CmakeMylibUser);
    writeFile("app/include/app.h", "");
    const std::filesystem::path app = _root / "app";
    const std::filesystem::path installed = app / "build" / "debug" / "deps" / "mylib" / "install" / "include" / "mylib" / "answer.h";
    makeDummy("clang-tidy", stubClangTidy(_root));

    auto header = runScrap({ "check", "include/app.h" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);
    ASSERT_EQ(header.exitCode, 0) << header.stderrText;
    EXPECT_FALSE(std::filesystem::exists(installed));

    auto untooled = runScrap({ "check" }, { realCompiler(), realCCompiler(), "PATH=" + tools.string() }, app, BuildTimeout);
    EXPECT_EQ(untooled.exitCode, 1);
    EXPECT_NE(untooled.stderrText.find("error: clang-tidy not found in PATH\n"), std::string::npos) << untooled.stderrText;
    EXPECT_FALSE(std::filesystem::exists(installed));

    auto checked = runScrap({ "check" }, { realCompiler(), realCCompiler(), *path }, app, BuildTimeout);
    ASSERT_TRUE(checked.exitedNormally) << checked.stderrText;
    EXPECT_EQ(checked.exitCode, 0) << checked.stderrText;
    EXPECT_TRUE(std::filesystem::exists(installed));
    EXPECT_NE(readFile("check-calls").find("src/main.cpp"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(app / "build" / "debug" / "obj"));
}
