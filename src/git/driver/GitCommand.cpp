#include "file/WholeFile.h"
#include "git/GitFetch.h"
#include "process/Subprocess.h"
#include "tool/ExternalTool.h"

#include <cstddef>
#include <expected>  // IWYU pragma: keep
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace scrap::Git {

namespace {

/// The number of digits of a commit id in a repository that uses SHA-256.
constexpr std::size_t Sha256IdLength = 64;

/// Turns off everything that has git place a file other than as recorded. The
/// attributes of a repository's own info directory win over all others.
constexpr std::string_view AsRecorded = "* -text -eol -crlf -ident -filter -working-tree-encoding\n";

/**
 * The variables that point git at a repository of the caller's, as when
 * scrap runs from a git hook, or choose the form of a new one.
 */
std::vector<std::string> repositoryVariables()
{
    return { "GIT_ALTERNATE_OBJECT_DIRECTORIES",
             "GIT_COMMON_DIR",
             "GIT_CONFIG",
             "GIT_DEFAULT_HASH",
             "GIT_DIR",
             "GIT_GRAFT_FILE",
             "GIT_IMPLICIT_WORK_TREE",
             "GIT_INDEX_FILE",
             "GIT_NAMESPACE",
             "GIT_NO_REPLACE_OBJECTS",
             "GIT_OBJECT_DIRECTORY",
             "GIT_PREFIX",
             "GIT_QUARANTINE_PATH",
             "GIT_REPLACE_REF_BASE",
             "GIT_SHALLOW_FILE",
             "GIT_WORK_TREE" };
}

/**
 * The git command, working on a bare repository of its own for one remote.
 */
class GitCommand {
public:
    /**
     * Make a bare repository named @p name in the work directory of
     * @p remote, for ids as long as @p idLength.
     */
    static std::expected<GitCommand, GitError> prepare(const Remote& remote, const std::string_view name, const std::size_t idLength)
    {
        auto program = Tool::findTool("git", remote.searchPaths);
        if (! program.has_value()) {
            return std::unexpected(GitNotFound{});
        }
        GitCommand git{ std::move(*program), remote, remote.workDirectory / name };
        std::vector<std::string> init{ "-c", "init.defaultObjectFormat=sha1", "init", "--quiet", "--bare", "--template=" };
        if (idLength == Sha256IdLength) {
            init.emplace_back("--object-format=sha256");
        }
        init.push_back(git._gitDirectory.string());
        if (auto made = git.run(std::move(init)); ! made.has_value()) {
            return std::unexpected(std::move(made.error()));
        }
        return git;
    }

    /**
     * Run git with @p arguments on the repository, and return what it wrote
     * when it succeeded.
     */
    [[nodiscard]] std::expected<std::string, GitError> onRepository(std::vector<std::string> arguments) const
    {
        std::vector<std::string> all{ "--git-dir=" + _gitDirectory.string(), "-c", "core.hooksPath=/dev/null", "-c", "gc.auto=0", "-c", "maintenance.auto=false" };
        all.insert(all.end(), std::make_move_iterator(arguments.begin()), std::make_move_iterator(arguments.end()));
        return run(std::move(all));
    }

    [[nodiscard]] const std::filesystem::path& gitDirectory() const
    {
        return _gitDirectory;
    }

private:
    GitCommand(std::filesystem::path program, const Remote& remote, std::filesystem::path gitDirectory)
        : _program(std::move(program))
        , _repository(remote.repository)
        , _workDirectory(remote.workDirectory)
        , _gitDirectory(std::move(gitDirectory))
    {
    }

    [[nodiscard]] std::expected<std::string, GitError> run(std::vector<std::string> arguments) const
    {
        arguments.insert(arguments.begin(), _program.string());
        auto completion = Process::runProgram(arguments,
                                              { .workingDirectory = _workDirectory,
                                                .capture = Process::OutputCapture::Combined,
                                                .group = Process::ProcessGroup::Caller,
                                                .timeout = std::nullopt,
                                                .outputLimit = std::nullopt,
                                                .environment = { .withheld = repositoryVariables(), .given = {} } });
        if (! completion.has_value()) {
            return std::unexpected(GitNotRun{ .program = _program, .code = completion.error() });
        }
        if (completion->exitCode != 0) {
            return std::unexpected(GitFailed{ .repository = _repository, .exitCode = completion->exitCode, .signal = completion->signal, .output = std::move(completion->output) });
        }
        return std::move(completion->output);
    }

    std::filesystem::path _program;
    std::string _repository;
    std::filesystem::path _workDirectory;
    std::filesystem::path _gitDirectory;
};

/**
 * Whether git ran to its end and refused what was asked.
 */
bool isRefusal(const GitError& error)
{
    const auto* failed = std::get_if<GitFailed>(&error);
    return (failed != nullptr) && failed->exitCode.has_value();
}

/**
 * The full name of the ref that @p kind and @p name stand for.
 */
std::string refNameOf(const RefKind kind, const std::string& name)
{
    switch (kind) {
    case RefKind::Tag:
        return "refs/tags/" + name;
    case RefKind::Branch:
        return "refs/heads/" + name;
    case RefKind::DefaultBranch:
        break;
    }
    return "HEAD";
}

/**
 * The id beside @p ref in @p listing, the lines ls-remote writes, or nothing.
 * A line of another form, such as a warning of ssh, is passed over.
 */
std::optional<std::string> idOf(const std::string_view ref, const std::string_view listing)
{
    std::string_view rest = listing;
    while (! rest.empty()) {
        const std::string_view line = rest.substr(0, rest.find('\n'));
        rest.remove_prefix(line.size() < rest.size() ? line.size() + 1 : line.size());
        if (const std::size_t tab = line.find('\t'); (tab != std::string_view::npos) && (line.substr(tab + 1) == ref)) {
            return std::string{ line.substr(0, tab) };
        }
    }
    return std::nullopt;
}

/**
 * Bring @p commit to the repository of @p git: alone when the server gives a
 * commit by its id, otherwise with every branch and tag.
 */
std::expected<void, GitError> fetchCommit(const GitCommand& git, const std::string& repository, const std::string& commit)
{
    const auto alone = git.onRepository({ "fetch", "--quiet", "--no-tags", "--no-recurse-submodules", "--depth=1", "--", repository, commit });
    if (alone.has_value()) {
        return {};
    }
    if (! isRefusal(alone.error())) {
        return std::unexpected(alone.error());
    }
    const auto all = git.onRepository({ "fetch", "--quiet", "--no-tags", "--no-recurse-submodules", "--", repository, "+refs/heads/*:refs/heads/*", "+refs/tags/*:refs/tags/*" });
    if (! all.has_value() && ! isRefusal(all.error())) {
        return std::unexpected(all.error());
    }
    // The commit may have come even when a branch or a tag could not be kept,
    // as when two names differ in case alone and the file system takes them
    // for one.
    const auto held = git.onRepository({ "cat-file", "-e", commit + "^{commit}" });
    if (held.has_value()) {
        return {};
    }
    if (! all.has_value()) {
        return std::unexpected(all.error());
    }
    if (isRefusal(held.error())) {
        return std::unexpected(CommitNotFound{ .repository = repository, .commit = commit });
    }
    return std::unexpected(held.error());
}

/**
 * Have the repository of @p git place files as they are recorded.
 */
std::expected<void, GitError> placeAsRecorded(const GitCommand& git)
{
    const std::filesystem::path info = git.gitDirectory() / "info";
    std::error_code ec;
    std::filesystem::create_directories(info, ec);
    if (ec) {
        return std::unexpected(WorkNotWritable{ .path = info, .code = ec });
    }
    const std::filesystem::path attributes = info / "attributes";
    if (const std::error_code failed = File::writeNewFile(attributes, AsRecorded)) {
        return std::unexpected(WorkNotWritable{ .path = attributes, .code = failed });
    }
    return {};
}

}  // anonymous namespace

std::expected<std::string, GitError> resolveRef(const Remote& remote, const RefKind kind, const std::string& name)
{
    const auto git = GitCommand::prepare(remote, "resolve.git", 0);
    if (! git.has_value()) {
        return std::unexpected(git.error());
    }
    const std::string ref = refNameOf(kind, name);
    const std::string peeled = ref + "^{}";
    const auto listing = git->onRepository({ "ls-remote", "--quiet", "--", remote.repository, ref, peeled });
    if (! listing.has_value()) {
        return std::unexpected(listing.error());
    }
    // An annotated tag is listed with its own id, and once more with the
    // commit it stands for.
    auto commit = idOf(peeled, *listing);
    if (! commit.has_value()) {
        commit = idOf(ref, *listing);
    }
    if (! commit.has_value()) {
        return std::unexpected(RefNotFound{ .repository = remote.repository, .kind = kind, .name = name });
    }
    return std::move(*commit);
}

std::expected<void, GitError> placeCommit(const Remote& remote, const std::string& commit, const std::filesystem::path& destination)
{
    const auto git = GitCommand::prepare(remote, "place.git", commit.size());
    if (! git.has_value()) {
        return std::unexpected(git.error());
    }
    if (auto fetched = fetchCommit(*git, remote.repository, commit); ! fetched.has_value()) {
        return fetched;
    }
    if (auto recorded = placeAsRecorded(*git); ! recorded.has_value()) {
        return recorded;
    }
    const auto placed = git->onRepository({ "--work-tree=" + destination.string(), "checkout", "--quiet", "--force", "--detach", commit });
    if (! placed.has_value()) {
        return std::unexpected(placed.error());
    }
    return {};
}

}  // namespace scrap::Git
