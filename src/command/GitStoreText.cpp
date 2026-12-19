#include "command/GitStoreText.h"

#include "command/PrintableText.h"
#include "command/UrlStoreText.h"
#include "git/GitFetch.h"
#include "project/DependencyGraph.h"
#include "store/GitStore.h"
#include "store/SourceEntries.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <variant>

namespace scrap::Command {

namespace {

constexpr std::string_view SubmoduleHint = "hint: name a commit of the dependency whose submodules can be fetched\n";

/**
 * @p reason, said of the submodule at @p failed when that is not the
 * repository of the dependency.
 */
std::string saidOf(const std::string& failed, const std::string& repository, const std::string_view reason)
{
    std::string text;
    if (failed != repository) {
        text += "its submodule from '";
        text += failed;
        text += "': ";
    }
    text += reason;
    return text;
}

/**
 * The lines that quote what git wrote, or nothing when it wrote nothing.
 */
std::string outputNote(const std::string_view output)
{
    const std::size_t last = output.find_last_not_of('\n');
    if (last == std::string_view::npos) {
        return {};
    }
    std::string text = "note: git wrote:\n";
    text += printableLines(output.substr(0, last + 1));
    text += '\n';
    return text;
}

/**
 * The line that says how to see what @p repository has.
 */
std::string listingHint(const std::string& repository, const std::string_view rest)
{
    std::string text = "hint: check that git ls-remote '";
    text += printableText(repository);
    text += "' ";
    text += rest;
    text += '\n';
    return text;
}

Project::SourceNotObtained describe(const Git::GitNotFound& /*error*/, const std::string& /*repository*/)
{
    return { .step = Project::ObtainStep::Fetch, .reason = "there is no git command on PATH", .note = {}, .hint = "hint: install git, and run the command again\n" };
}

Project::SourceNotObtained describe(const Git::GitNotRun& error, const std::string& /*repository*/)
{
    return { .step = Project::ObtainStep::Fetch, .reason = "cannot run '" + error.program.string() + "': " + error.code.message(), .note = {}, .hint = "hint: check that the git command on PATH runs\n" };
}

Project::SourceNotObtained describe(const Git::GitFailed& error, const std::string& repository)
{
    const std::string ending = error.signal.has_value() ? "git was stopped by signal " + std::to_string(*error.signal) : "git exited with status " + std::to_string(error.exitCode.value_or(1));
    return { .step = Project::ObtainStep::Fetch, .reason = saidOf(error.repository, repository, ending), .note = outputNote(error.output), .hint = listingHint(error.repository, "succeeds") };
}

Project::SourceNotObtained describe(const Git::RefNotFound& error, const std::string& repository)
{
    std::string reason = "the repository has no default branch";
    if (error.kind != Git::RefKind::DefaultBranch) {
        reason = (error.kind == Git::RefKind::Tag) ? "the repository has no tag '" : "the repository has no branch '";
        reason += error.name;
        reason += '\'';
    }
    return { .step = Project::ObtainStep::Fetch, .reason = saidOf(error.repository, repository, reason), .note = {}, .hint = listingHint(error.repository, "lists what the dependency names") };
}

Project::SourceNotObtained describe(const Git::CommitNotFound& error, const std::string& repository)
{
    return { .step = Project::ObtainStep::Fetch,
             .reason = saidOf(error.repository, repository, "the repository has no commit " + error.commit),
             .note = {},
             .hint = (error.repository == repository) ? std::string{ "hint: check that the repository still has the commit the dependency names\n" } : std::string{ SubmoduleHint } };
}

Project::SourceNotObtained describe(const Git::SubmoduleWithoutUrl& error, const std::string& repository)
{
    return { .step = Project::ObtainStep::Fetch,
             .reason = saidOf(error.repository, repository, ".gitmodules gives no url for the submodule at '" + error.path + "'"),
             .note = {},
             .hint = std::string{ SubmoduleHint } };
}

Project::SourceNotObtained describe(const Git::WorkNotWritable& error, const std::string& /*repository*/)
{
    return describeUnwrittenStore({ .path = error.path, .code = error.code });
}

Project::SourceNotObtained describe(const Store::StoreNotWritable& error, const std::string& /*repository*/)
{
    return describeUnwrittenStore(error);
}

Project::SourceNotObtained describe(const Git::GitError& error, const std::string& repository)
{
    return std::visit(
        [&](const auto& each) {
        return describe(each, repository);
    },
        error);
}

}  // anonymous namespace

Project::SourceNotObtained describeGitFailure(const Store::GitStoreError& error, const std::string& repository)
{
    return std::visit(
        [&](const auto& each) {
        return describe(each, repository);
    },
        error);
}

}  // namespace scrap::Command
