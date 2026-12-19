#include "file/WholeFile.h"
#include "git/GitFetch.h"
#include "git/Submodules.h"
#include "process/Subprocess.h"
#include "tool/ExternalTool.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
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
             "GIT_ATTR_SOURCE",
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
 * Who named the repository git is to fetch from.
 */
enum class NamedBy : std::uint8_t {
    User,
    Repository,  ///< Another repository, which git trusts with fewer protocols.
};

/**
 * How a repository names its objects.
 */
enum class ObjectFormat : std::uint8_t {
    Sha1,
    Sha256,
};

/**
 * The format of the repository that has a commit with the id @p commit.
 */
ObjectFormat objectFormatOf(const std::string_view commit)
{
    return commit.size() == Sha256IdLength ? ObjectFormat::Sha256 : ObjectFormat::Sha1;
}

/**
 * The git command, working on a bare repository of its own for one remote.
 */
class GitCommand {
public:
    /**
     * Make a bare repository named @p name in the work directory of
     * @p remote, whose objects are named as @p format says.
     */
    static std::expected<GitCommand, GitError> prepare(const Remote& remote, const NamedBy namedBy, const std::string_view name, const ObjectFormat format)
    {
        auto program = Tool::findTool("git", remote.searchPaths);
        if (! program.has_value()) {
            return std::unexpected(GitNotFound{});
        }
        GitCommand git{ std::move(*program), remote, namedBy, remote.workDirectory / name };
        std::vector<std::string> init{ "-c", "init.defaultObjectFormat=sha1", "init", "--quiet", "--bare", "--template=" };
        if (format == ObjectFormat::Sha256) {
            init.emplace_back("--object-format=sha256");
        }
        init.push_back(git._gitDirectory.string());
        if (auto made = git.run(std::move(init), Process::OutputCapture::Combined); ! made.has_value()) {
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
        return run(forRepository(std::move(arguments)), Process::OutputCapture::Combined);
    }

    /**
     * Run git with @p arguments on the repository, and return its answer
     * without the warnings it may write beside it.
     */
    [[nodiscard]] std::expected<std::string, GitError> ask(const std::vector<std::string>& arguments) const
    {
        auto answer = run(forRepository(arguments), Process::OutputCapture::StandardOutput);
        // Asked once more, git says what is wrong.
        return answer.has_value() ? std::move(answer) : onRepository(arguments);
    }

    [[nodiscard]] const std::filesystem::path& gitDirectory() const
    {
        return _gitDirectory;
    }

private:
    GitCommand(std::filesystem::path program, const Remote& remote, const NamedBy namedBy, std::filesystem::path gitDirectory)
        : _program(std::move(program))
        , _repository(remote.repository)
        , _workDirectory(remote.workDirectory)
        , _gitDirectory(std::move(gitDirectory))
        , _environment{ .withheld = repositoryVariables(), .given = {} }
    {
        if (namedBy == NamedBy::Repository) {
            _environment.given.emplace_back("GIT_PROTOCOL_FROM_USER=0");
        }
    }

    [[nodiscard]] std::vector<std::string> forRepository(std::vector<std::string> arguments) const
    {
        std::vector<std::string> all{ "--git-dir=" + _gitDirectory.string(), "-c", "gc.auto=0", "-c", "maintenance.auto=false" };
        all.insert(all.end(), std::make_move_iterator(arguments.begin()), std::make_move_iterator(arguments.end()));
        return all;
    }

    [[nodiscard]] std::expected<std::string, GitError> run(std::vector<std::string> arguments, const Process::OutputCapture capture) const
    {
        arguments.insert(arguments.begin(), { _program.string(), "-c", "core.hooksPath=/dev/null" });
        auto completion = Process::runProgram(arguments,
                                              { .workingDirectory = _workDirectory,
                                                .capture = capture,
                                                .group = Process::ProcessGroup::Caller,
                                                .timeout = std::nullopt,
                                                .outputLimit = std::nullopt,
                                                .environment = _environment });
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
    Process::EnvironmentChanges _environment;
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

/**
 * A commit and where its files go.
 */
struct Placement {
    Remote remote;
    NamedBy namedBy = NamedBy::User;
    std::string commit;
    std::filesystem::path destination;
};

/**
 * What to place for the submodules of @p parent, whose files are in place.
 */
std::expected<std::vector<Placement>, GitError> submodulesOf(const GitCommand& git, const Placement& parent)
{
    const auto tree = git.ask({ "ls-tree", "-r", "-z", "--full-tree", parent.commit });
    if (! tree.has_value()) {
        return std::unexpected(tree.error());
    }
    const std::vector<Submodule> submodules = submodulesIn(*tree);
    if (submodules.empty()) {
        return {};
    }
    const std::string file = parent.commit + ":.gitmodules";
    if (const auto held = git.onRepository({ "cat-file", "-e", file }); ! held.has_value()) {
        if (isRefusal(held.error())) {
            return {};
        }
        return std::unexpected(held.error());
    }
    const auto entries = git.ask({ "config", "-z", "--blob", file, "--list" });
    if (! entries.has_value()) {
        return std::unexpected(entries.error());
    }
    const std::vector<SubmoduleSettings> settings = submoduleSettingsIn(*entries);

    std::vector<Placement> placements;
    for (const Submodule& submodule : submodules) {
        const auto listed = std::ranges::find(settings, submodule.path, &SubmoduleSettings::path);
        if ((listed == settings.end()) || (listed->update == "none")) {
            continue;
        }
        if (listed->url.empty()) {
            return std::unexpected(SubmoduleWithoutUrl{ .repository = parent.remote.repository, .path = submodule.path });
        }
        std::filesystem::path destination = parent.destination / submodule.path;
        if (const std::error_code unfit = checkSubmodulePlace(parent.destination, submodule.path)) {
            return std::unexpected(WorkNotWritable{ .path = std::move(destination), .code = unfit });
        }
        Remote remote{ .repository = submoduleUrl(parent.remote.repository, listed->url), .searchPaths = parent.remote.searchPaths, .workDirectory = parent.remote.workDirectory };
        placements.push_back({ .remote = std::move(remote), .namedBy = NamedBy::Repository, .commit = submodule.commit, .destination = std::move(destination) });
    }
    return placements;
}

/**
 * Place the files of one commit, with git working in the directory @p name,
 * and return what to place for its submodules.
 */
std::expected<std::vector<Placement>, GitError> placeFiles(const Placement& placement, const std::string_view name)
{
    const auto git = GitCommand::prepare(placement.remote, placement.namedBy, name, objectFormatOf(placement.commit));
    if (! git.has_value()) {
        return std::unexpected(git.error());
    }
    if (const auto fetched = fetchCommit(*git, placement.remote.repository, placement.commit); ! fetched.has_value()) {
        return std::unexpected(fetched.error());
    }
    if (const auto recorded = placeAsRecorded(*git); ! recorded.has_value()) {
        return std::unexpected(recorded.error());
    }
    // A submodule is placed by a fetch of its own, whatever the user has git do.
    const auto placed = git->onRepository({ "--work-tree=" + placement.destination.string(), "-c", "core.symlinks=true", "-c", "submodule.recurse=false", "checkout", "--quiet", "--force", "--detach", placement.commit });
    if (! placed.has_value()) {
        return std::unexpected(placed.error());
    }
    return submodulesOf(*git, placement);
}

}  // anonymous namespace

std::expected<std::string, GitError> resolveRef(const Remote& remote, const RefKind kind, const std::string& name)
{
    const auto git = GitCommand::prepare(remote, NamedBy::User, "resolve.git", ObjectFormat::Sha1);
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
    std::vector<Placement> pending{ { .remote = remote, .namedBy = NamedBy::User, .commit = commit, .destination = destination } };
    for (std::size_t count = 0; ! pending.empty(); ++count) {
        const Placement next = std::move(pending.back());
        pending.pop_back();
        auto submodules = placeFiles(next, "place-" + std::to_string(count) + ".git");
        if (! submodules.has_value()) {
            return std::unexpected(std::move(submodules.error()));
        }
        pending.insert(pending.end(), std::make_move_iterator(submodules->begin()), std::make_move_iterator(submodules->end()));
    }
    return {};
}

}  // namespace scrap::Git
