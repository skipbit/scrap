#include "project/ManifestEdit.h"

#include "project/Manifest.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace scrap::Project;

namespace {

/// What stands for a text that a manifest is not edited to.
constexpr std::string_view Refused = "<refused>";

const DependencySource Fmt = PathSource{ .path = "../fmt" };

/**
 * @p text with a path dependency named fmt.
 */
std::string withFmt(const std::string_view text)
{
    return withDependency(text, { .name = "fmt", .source = Fmt }).value_or(std::string{ Refused });
}

/**
 * The line that declares a dependency on @p source named fmt.
 */
std::string lineOf(const DependencySource& source, const bool forwardsPublicSettings = false)
{
    return withDependency("[dependencies]\n", { .name = "fmt", .source = source, .forwardsPublicSettings = forwardsPublicSettings }).value_or(std::string{ Refused });
}

/**
 * @p text without its dependency fmt.
 */
std::string withoutFmt(const std::string_view text)
{
    const auto edited = withoutDependency(text, "fmt");
    return edited.has_value() ? edited->text : std::string{ Refused };
}

/**
 * The lines of the comments that taking fmt out of @p text reports.
 */
std::vector<LineRange> keptBy(const std::string_view text)
{
    const auto edited = withoutDependency(text, "fmt");
    return edited.has_value() ? edited->commentsKept : std::vector<LineRange>{};
}

}  // namespace

/**
 * A dependency follows the last one of the table, whatever the order of the
 * names, and before the comments and tables after it.
 */
TEST(ManifestEditTest, AddsADependencyAfterTheLastOne)
{
    EXPECT_EQ(withFmt("# top\n[dependencies]\n# first\nzlib  = { path = '../z' } # why\na.path = '../a'\n# tail\n\n# style\n[format]\nstyle = 'file'\n"),
              "# top\n[dependencies]\n# first\nzlib  = { path = '../z' } # why\na.path = '../a'\nfmt = { path = \"../fmt\" }\n# tail\n\n# style\n[format]\nstyle = 'file'\n");
}

/**
 * The value of the last dependency can take several lines, one of which looks
 * like a header.
 */
TEST(ManifestEditTest, AddsADependencyAfterAValueOfSeveralLines)
{
    EXPECT_EQ(withFmt("[dependencies]\ng = { path = '../g', libs = [\n  'a',\n  'b'\n] }\n[format]\n"),
              "[dependencies]\ng = { path = '../g', libs = [\n  'a',\n  'b'\n] }\nfmt = { path = \"../fmt\" }\n[format]\n");
    EXPECT_EQ(withFmt("[dependencies]\ng = { path = '''\n[format]\n''' }\n"),
              "[dependencies]\ng = { path = '''\n[format]\n''' }\nfmt = { path = \"../fmt\" }\n");
}

/**
 * A manifest without the table gets it, at the end or before the tables of
 * single dependencies and the comments on the first of them.
 */
TEST(ManifestEditTest, AddsTheTableAManifestLacks)
{
    EXPECT_EQ(withFmt(""), "[dependencies]\nfmt = { path = \"../fmt\" }\n");
    EXPECT_EQ(withFmt("[package]\nname = 'app'\n"), "[package]\nname = 'app'\n\n[dependencies]\nfmt = { path = \"../fmt\" }\n");
    EXPECT_EQ(withFmt("[package]\nname = 'app'\n\n"), "[package]\nname = 'app'\n\n[dependencies]\nfmt = { path = \"../fmt\" }\n");
    EXPECT_EQ(withFmt("[package]\nname = 'app'\n\n# tests\n[dependencies.gtest]\npath = '../g'\n"),
              "[package]\nname = 'app'\n\n[dependencies]\nfmt = { path = \"../fmt\" }\n\n# tests\n[dependencies.gtest]\npath = '../g'\n");
}

/**
 * The table is found where it stands after the tables of single dependencies,
 * empty, or with its name in quotes.
 */
TEST(ManifestEditTest, AddsADependencyToTheTableWhereverItStands)
{
    EXPECT_EQ(withFmt("[dependencies.gtest]\npath = '../g'\n\n[ \"dependencies\" ] # all\n# none yet\n\n[format]\n"),
              "[dependencies.gtest]\npath = '../g'\n\n[ \"dependencies\" ] # all\nfmt = { path = \"../fmt\" }\n# none yet\n\n[format]\n");
}

/**
 * The lines added end as those of the manifest do, and a last line without an
 * end gets one.
 */
TEST(ManifestEditTest, KeepsHowLinesEnd)
{
    EXPECT_EQ(withFmt("[dependencies]\r\na.path = '../a'"), "[dependencies]\r\na.path = '../a'\r\nfmt = { path = \"../fmt\" }\r\n");
    EXPECT_EQ(withFmt("[package]\r\nname = 'app'\r\n"), "[package]\r\nname = 'app'\r\n\r\n[dependencies]\r\nfmt = { path = \"../fmt\" }\r\n");
}

/**
 * Each source is written with the keys it is read from.
 */
TEST(ManifestEditTest, WritesEachSource)
{
    EXPECT_EQ(lineOf(GitSource{ .repository = "https://e.org/f.git", .point = GitPointKind::DefaultBranch, .pointName = {} }), "[dependencies]\nfmt = { git = \"https://e.org/f.git\" }\n");
    EXPECT_EQ(lineOf(GitSource{ .repository = "https://e.org/f.git", .point = GitPointKind::Tag, .pointName = "v1" }), "[dependencies]\nfmt = { git = \"https://e.org/f.git\", tag = \"v1\" }\n");
    EXPECT_EQ(lineOf(UrlSource{ .url = "https://e.org/f.tar.xz", .sha256 = std::nullopt }), "[dependencies]\nfmt = { url = \"https://e.org/f.tar.xz\" }\n");
    EXPECT_EQ(lineOf(UrlSource{ .url = "https://e.org/f.tar.xz", .sha256 = "ab" }, true), "[dependencies]\nfmt = { url = \"https://e.org/f.tar.xz\", sha256 = \"ab\", public = true }\n");
}

/**
 * A table of the dependency goes to the end, whatever the manifest holds, and
 * another table can follow it.
 */
TEST(ManifestEditTest, AddsATableOfTheDependency)
{
    const NewDependency fmt{ .name = "fmt", .source = GitSource{ .repository = "https://e.org/f.git", .point = GitPointKind::Branch, .pointName = "main" }, .forwardsPublicSettings = true, .form = DeclarationForm::Table };

    EXPECT_EQ(withDependency("[dependencies]\na.path = '../a'\n\n[format]\nstyle = 'file'", fmt),
              "[dependencies]\na.path = '../a'\n\n[format]\nstyle = 'file'\n\n[dependencies.fmt]\ngit = \"https://e.org/f.git\"\nbranch = \"main\"\npublic = true\n");
    EXPECT_EQ(withDependency("dependencies = { a = { path = '../a' } }\n", fmt), std::nullopt);
}

/**
 * A name and a value that TOML reads otherwise are quoted and escaped.
 */
TEST(ManifestEditTest, EscapesWhatTomlReadsOtherwise)
{
    EXPECT_EQ(withDependency("[dependencies]\n", { .name = "a.b c", .source = PathSource{ .path = "../x\"y\tz" } }), "[dependencies]\n\"a.b c\" = { path = \"../x\\\"y\\u0009z\" }\n");
}

/**
 * Dependencies in one value, or under dotted keys of the root, take no line
 * of their own.
 */
TEST(ManifestEditTest, RefusesATableThatTakesNoLine)
{
    EXPECT_EQ(withFmt("dependencies = { a = { path = '../a' } }\n"), Refused);
    EXPECT_EQ(withFmt("dependencies.a.path = '../a'\n"), Refused);
    EXPECT_EQ(withoutFmt("dependencies = { fmt = { path = '../a' } }\n"), Refused);
    EXPECT_EQ(withFmt("[dependencies\n"), Refused);
    EXPECT_EQ(withoutFmt("[dependencies\n"), Refused);
}

/**
 * A name already there is not declared again.
 */
TEST(ManifestEditTest, RefusesASecondDeclaration)
{
    EXPECT_EQ(withFmt("[dependencies]\nfmt = { path = '../a' }\n"), Refused);
    EXPECT_EQ(withFmt("[dependencies.fmt]\npath = '../a'\n"), Refused);
}

/**
 * The line of a dependency goes with the comment on it, and the table stays.
 */
TEST(ManifestEditTest, TakesOutTheLineOfADependency)
{
    EXPECT_EQ(withoutFmt("[dependencies]\na.path = '../a'\nfmt  = { path = '../fmt' } # why\nfmtlib.path = '../b'\n"), "[dependencies]\na.path = '../a'\nfmtlib.path = '../b'\n");
    EXPECT_EQ(withoutFmt("[dependencies]\n\"fmt\" = { path = '../fmt', libs = [\n  'a' # one\n] }\n"), "[dependencies]\n");
    EXPECT_EQ(withoutFmt("[dependencies]\r\nfmt.git = 'https://e.org/f.git'\r\nfmt.tag = 'v1'\r\n[format]\r\n"), "[dependencies]\r\n[format]\r\n");
}

/**
 * Every table of a dependency goes, with the comments in and between them;
 * those below the last one stay.
 */
TEST(ManifestEditTest, TakesOutTheTablesOfADependency)
{
    EXPECT_EQ(withoutFmt("[package]\nname = 'app'\n\n[dependencies.fmt]\n# where\npath = '../fmt'\n\n# how\n[dependencies.fmt.lib]\nsrc = ['a.c']\n# tail\n\n# style\n[format]\nstyle = 'file'\n"),
              "[package]\nname = 'app'\n\n# tail\n\n# style\n[format]\nstyle = 'file'\n");
    EXPECT_EQ(withoutFmt("[dependencies.fmt]\npath = '../fmt'\n# style\n[format]\n"), "# style\n[format]\n");
    EXPECT_EQ(withoutFmt("[dependencies.fmt]\npath = '../fmt'\n\n[format]\n\n[dependencies.fmt.lib.public]\ninclude-dirs = ['.']\n"), "[format]\n");
}

/**
 * The empty line that would be left beside another one goes; one between two
 * dependencies stays.
 */
TEST(ManifestEditTest, LeavesNoSecondEmptyLine)
{
    EXPECT_EQ(withoutFmt("[dependencies]\na.path = '../a'\n\nfmt.path = '../fmt'\n\nb.path = '../b'\n"), "[dependencies]\na.path = '../a'\n\nb.path = '../b'\n");
    EXPECT_EQ(withoutFmt("[dependencies]\na.path = '../a'\nfmt.path = '../fmt'\n\nb.path = '../b'\n"), "[dependencies]\na.path = '../a'\n\nb.path = '../b'\n");
    EXPECT_EQ(withoutFmt("[package]\nname = 'app'\n\n[dependencies.fmt]\npath = '../fmt'\n"), "[package]\nname = 'app'\n");
}

/**
 * The comments right above a dependency stay and are reported by their lines
 * in the new text.
 */
TEST(ManifestEditTest, KeepsAndReportsTheCommentsAbove)
{
    constexpr std::string_view Text = "[dependencies]\n# apart\n\n# one\n# two\nfmt.path = '../fmt'\nb.path = '../b'\n";

    EXPECT_EQ(withoutFmt(Text), "[dependencies]\n# apart\n\n# one\n# two\nb.path = '../b'\n");
    EXPECT_EQ(keptBy(Text), (std::vector<LineRange>{ { .first = 4, .last = 5 } }));
    EXPECT_TRUE(keptBy("[dependencies]\n# apart\n\nfmt.path = '../fmt'\n").empty());
    EXPECT_EQ(keptBy("# a\n[dependencies.fmt]\npath = '../fmt'\n\n[format]\n\n# b\n[dependencies.fmt.lib]\nsrc = ['a.c']\n"), (std::vector<LineRange>{ { .first = 1, .last = 1 }, { .first = 5, .last = 5 } }));
}

/**
 * The comments right below a table are reported too, with those above it as one
 * range, unless they are those of the next statement.
 */
TEST(ManifestEditTest, KeepsAndReportsTheCommentsBelowATable)
{
    constexpr std::string_view Text = "[package]\n\n[dependencies.fmt]\npath = '../fmt'\n# [dependencies.old]\n# path = '../old'\n\n[format]\n";

    EXPECT_EQ(withoutFmt(Text), "[package]\n\n# [dependencies.old]\n# path = '../old'\n\n[format]\n");
    EXPECT_EQ(keptBy(Text), (std::vector<LineRange>{ { .first = 3, .last = 4 } }));
    EXPECT_EQ(withoutFmt("# a\n[dependencies.fmt]\npath = '../fmt'\n# b"), "# a\n# b");
    EXPECT_EQ(keptBy("# a\n[dependencies.fmt]\npath = '../fmt'\n# b"), (std::vector<LineRange>{ { .first = 1, .last = 2 } }));
    EXPECT_TRUE(keptBy("[dependencies.fmt]\npath = '../fmt'\n# style\n[format]\n").empty());
}

/**
 * Taking out what was added gives back the text.
 */
TEST(ManifestEditTest, TakesOutWhatItAdded)
{
    constexpr std::string_view Text = "[dependencies]\n# first\na.path = '../a'\n\n[format]\n";

    EXPECT_EQ(withoutFmt(withFmt(Text)), Text);
}

/**
 * A dependency the manifest does not declare cannot be taken out.
 */
TEST(ManifestEditTest, TakesOutOnlyWhatIsDeclared)
{
    EXPECT_EQ(withoutFmt("[dependencies]\na.path = '../a'\n[format.fmt]\n"), Refused);
}
