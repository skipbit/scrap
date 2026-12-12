#include "project/ManifestParser.h"

#include "project/LanguageStandard.h"
#include "project/Manifest.h"
#include "project/ManifestError.h"
#include "support/TempDirectory.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace scrap::Project;
using scrap::TestSupport::TempDirectory;

namespace {

constexpr std::string_view ManifestName = "scrap.toml";

}  // namespace

/**
 * A complete manifest yields the package fields and the declared targets.
 */
TEST(ManifestParserTest, ParsesPackageAndDeclaredTargets)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"
std = "20"

[[bin]]
name = "my-app"
src = "src/main.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_EQ(manifest->package.name, "my-app");
    EXPECT_EQ(manifest->package.version, "0.1.0");
    EXPECT_EQ(manifest->package.standard, LanguageStandard::Cxx20);
    ASSERT_EQ(manifest->targets.size(), 1);
    EXPECT_EQ(manifest->targets[0].kind, TargetKind::Executable);
    EXPECT_EQ(manifest->targets[0].name, "my-app");
    EXPECT_EQ(manifest->targets[0].source, "src/main.cpp");
}

/**
 * package.std is optional and defaults to the standard the project targets.
 */
TEST(ManifestParserTest, DefaultsStandardWhenAbsent)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_EQ(manifest->package.standard, LanguageStandard::Cxx23);
}

/**
 * Each standard is written as its number.
 */
TEST(ManifestParserTest, ReadsEveryStandardByItsNumber)
{
    for (const LanguageStandard standard : supportedLanguageStandards()) {
        std::string text = "[package]\nname = \"a\"\nversion = \"0.1.0\"\nstd = \"";
        text += standardNumber(standard);
        text += "\"\n";

        const auto manifest = parseManifest(text, ManifestName);

        ASSERT_TRUE(manifest.has_value()) << text;
        EXPECT_EQ(manifest->package.standard, standard) << text;
    }
}

/**
 * A standard this version does not accept is reported at the value with the
 * ones it does, so the compiler is never handed a spelling it would reject.
 */
TEST(ManifestParserTest, ReportsAStandardItDoesNotAccept)
{
    constexpr std::string_view text = "[package]\nname = \"a\"\nversion = \"0.1.0\"\nstd = \"gnu23\"\n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(describe(manifest.error()),
              "scrap.toml:4:7: error: package.std: unsupported standard; "
              "expected one of \"11\", \"14\", \"17\", \"20\", \"23\", \"26\"");
}

/**
 * Only the number is read: a standard spelled as the compiler takes it, or a
 * number no standard carries, is not guessed at.
 */
TEST(ManifestParserTest, ReadsOnlyTheNumberOfAStandard)
{
    for (const std::string_view value : { "c++23", "2b", "98", "24", " 23", "23 " }) {
        std::string text = "[package]\nname = \"a\"\nversion = \"0.1.0\"\nstd = \"";
        text += value;
        text += "\"\n";

        const auto manifest = parseManifest(text, ManifestName);

        ASSERT_FALSE(manifest.has_value()) << value;
        EXPECT_EQ(manifest.error().key, "package.std") << value;
    }
}

/**
 * C sources are built against C17 unless package.c-std says otherwise, and
 * the standard of the C++ sources does not decide it.
 */
TEST(ManifestParserTest, DefaultsCStandardWhenAbsent)
{
    constexpr std::string_view text = "[package]\nname = \"a\"\nversion = \"0.1.0\"\nstd = \"26\"\n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_EQ(manifest->package.cStandard, CStandard::C17);
}

/**
 * Each C standard is written as its number.
 */
TEST(ManifestParserTest, ReadsEveryCStandardByItsNumber)
{
    for (const CStandard standard : supportedCStandards()) {
        std::string text = "[package]\nname = \"a\"\nversion = \"0.1.0\"\nc-std = \"";
        text += standardNumber(standard);
        text += "\"\n";

        const auto manifest = parseManifest(text, ManifestName);

        ASSERT_TRUE(manifest.has_value()) << text;
        EXPECT_EQ(manifest->package.cStandard, standard) << text;
    }
}

/**
 * A C standard this version does not accept is reported at the value with
 * the ones it does, as a C++ standard is.
 */
TEST(ManifestParserTest, ReportsACStandardItDoesNotAccept)
{
    for (const std::string_view value : { "gnu17", "c17", "89", "14", "18", "2x" }) {
        std::string text = "[package]\nname = \"a\"\nversion = \"0.1.0\"\nc-std = \"";
        text += value;
        text += "\"\n";

        const auto manifest = parseManifest(text, ManifestName);

        ASSERT_FALSE(manifest.has_value()) << value;
        EXPECT_EQ(describe(manifest.error()),
                  "scrap.toml:4:9: error: package.c-std: unsupported standard; "
                  "expected one of \"99\", \"11\", \"17\", \"23\"")
            << value;
    }
}

/**
 * The standard is written as a string, as the other package fields are.
 */
TEST(ManifestParserTest, ReportsAStandardWrittenAsANumber)
{
    constexpr std::string_view text = "[package]\nname = \"a\"\nversion = \"0.1.0\"\nstd = 23\n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(describe(manifest.error()), "scrap.toml:4:7: error: package.std: must be a string");
}

/**
 * A manifest that declares no targets parses, leaving the inference to the
 * caller rather than guessing here.
 */
TEST(ManifestParserTest, LeavesTargetsEmptyWhenNoneDeclared)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(manifest->targets.empty());
    EXPECT_FALSE(manifest->declaresTargets);
}

/**
 * [[lib]] entries become library targets, alongside any executables.
 */
TEST(ManifestParserTest, ParsesLibraryTargets)
{
    constexpr std::string_view text = R"(
[package]
name = "my-lib"
version = "0.1.0"

[[lib]]
name = "my-lib"
src = "src/lib.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    ASSERT_EQ(manifest->targets.size(), 1);
    EXPECT_EQ(manifest->targets[0].kind, TargetKind::Library);
    EXPECT_EQ(manifest->targets[0].source, "src/lib.cpp");
}

/**
 * A library may leave out src, since it is built from the sources below src/.
 */
TEST(ManifestParserTest, ParsesALibraryWithoutSource)
{
    constexpr std::string_view text = R"(
[package]
name = "my-lib"
version = "0.1.0"

[[lib]]
name = "my-lib"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    ASSERT_EQ(manifest->targets.size(), 1);
    EXPECT_EQ(manifest->targets[0].kind, TargetKind::Library);
    EXPECT_TRUE(manifest->targets[0].source.empty());
}

/**
 * Tables reserved for later versions are accepted and left unread, so a
 * manifest that declares them still loads.
 */
TEST(ManifestParserTest, AcceptsTablesReservedForLaterVersions)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[scripts]
lint = "scripts/lint.sh"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_EQ(manifest->package.name, "my-app");
}

/**
 * [toolchain] name is read as written, a specifier or system, and a
 * manifest without the table chooses none.
 */
TEST(ManifestParserTest, ReadsTheToolchainItChooses)
{
    const std::string package = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n";

    const auto specifier = parseManifest(package + "[toolchain]\nname = \"gcc@15.2.0\"\n", ManifestName);
    ASSERT_TRUE(specifier.has_value()) << describe(specifier.error());
    EXPECT_EQ(specifier->toolchain, std::optional<std::string>{ "gcc@15.2.0" });

    const auto system = parseManifest(package + "[toolchain]\nname = \"system\"\n", ManifestName);
    ASSERT_TRUE(system.has_value()) << describe(system.error());
    EXPECT_EQ(system->toolchain, std::optional<std::string>{ "system" });

    const auto none = parseManifest(package, ManifestName);
    ASSERT_TRUE(none.has_value()) << describe(none.error());
    EXPECT_FALSE(none->toolchain.has_value());
}

/**
 * [toolchain] holds name alone, and the name must be system or a specifier;
 * each fault points at where it was written.
 */
TEST(ManifestParserTest, ReportsAToolchainItCannotUse)
{
    const std::string package = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n";
    const auto fault = [&](const std::string& toolchain) {
        const auto manifest = parseManifest(package + toolchain, ManifestName);
        return manifest.has_value() ? std::string{ "<read>" } : describe(manifest.error());
    };

    const auto notATable = parseManifest("toolchain = \"gcc\"\n" + package, ManifestName);
    ASSERT_FALSE(notATable.has_value());
    EXPECT_EQ(describe(notATable.error()), "scrap.toml:1:13: error: toolchain: must be a table");
    EXPECT_EQ(fault("[toolchain]\nname = \"gcc\"\nversion = \"15\"\n"),
              "scrap.toml:6:11: error: toolchain.version: unknown key; expected one of name");
    EXPECT_EQ(fault("[toolchain]\n"), "scrap.toml:4:1: error: toolchain.name: required key is missing");
    EXPECT_EQ(fault("[toolchain]\nname = 15\n"), "scrap.toml:5:8: error: toolchain.name: must be a string");
    EXPECT_EQ(fault("[toolchain]\nname = \"gcc@\"\n"),
              "scrap.toml:5:8: error: toolchain.name: is neither system nor a toolchain specifier: it names no version after '@'");
}

/**
 * [format] style and [check] checks are read as written, with or without
 * the tool named, and a manifest without the tables names neither.
 */
TEST(ManifestParserTest, ReadsTheStyleAndTheChecksItNames)
{
    const std::string package = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n";

    const auto named = parseManifest(package + "[format]\ntool = \"clang-format\"\nstyle = \"{BasedOnStyle: llvm, IndentWidth: 4}\"\n"
                                         + "[check]\ntool = \"clang-tidy\"\nchecks = \"bugprone-*,-bugprone-easily-swappable-parameters\"\n",
                                     ManifestName);
    ASSERT_TRUE(named.has_value()) << describe(named.error());
    EXPECT_EQ(named->formatStyle, std::optional<std::string>{ "{BasedOnStyle: llvm, IndentWidth: 4}" });
    EXPECT_EQ(named->enabledChecks, std::optional<std::string>{ "bugprone-*,-bugprone-easily-swappable-parameters" });

    const auto withoutTool = parseManifest(package + "[format]\nstyle = \"llvm\"\n[check]\nchecks = \"modernize-*\"\n", ManifestName);
    ASSERT_TRUE(withoutTool.has_value()) << describe(withoutTool.error());
    EXPECT_EQ(withoutTool->formatStyle, std::optional<std::string>{ "llvm" });
    EXPECT_EQ(withoutTool->enabledChecks, std::optional<std::string>{ "modernize-*" });

    const auto toolAlone = parseManifest(package + "[format]\ntool = \"clang-format\"\n[check]\ntool = \"clang-tidy\"\n", ManifestName);
    ASSERT_TRUE(toolAlone.has_value()) << describe(toolAlone.error());
    EXPECT_FALSE(toolAlone->formatStyle.has_value());
    EXPECT_FALSE(toolAlone->enabledChecks.has_value());

    const auto none = parseManifest(package, ManifestName);
    ASSERT_TRUE(none.has_value()) << describe(none.error());
    EXPECT_FALSE(none->formatStyle.has_value());
    EXPECT_FALSE(none->enabledChecks.has_value());
}

/**
 * [format] and [check] each hold tool and one setting, the tool may only be
 * the one scrap runs, and each fault points at where it was written.
 */
TEST(ManifestParserTest, ReportsAFormatOrCheckTableItCannotUse)
{
    const std::string package = "[package]\nname = \"app\"\nversion = \"0.1.0\"\n";
    const auto fault = [&](const std::string& table) {
        const auto manifest = parseManifest(package + table, ManifestName);
        return manifest.has_value() ? std::string{ "<read>" } : describe(manifest.error());
    };

    const auto formatNotATable = parseManifest("format = \"llvm\"\n" + package, ManifestName);
    ASSERT_FALSE(formatNotATable.has_value());
    EXPECT_EQ(describe(formatNotATable.error()), "scrap.toml:1:10: error: format: must be a table");
    const auto checkNotATable = parseManifest("check = \"*\"\n" + package, ManifestName);
    ASSERT_FALSE(checkNotATable.has_value());
    EXPECT_EQ(describe(checkNotATable.error()), "scrap.toml:1:9: error: check: must be a table");
    EXPECT_EQ(fault("[format]\nchecks = \"*\"\n"), "scrap.toml:5:10: error: format.checks: unknown key; expected one of tool style");
    EXPECT_EQ(fault("[check]\nstyle = \"llvm\"\n"), "scrap.toml:5:9: error: check.style: unknown key; expected one of tool checks");
    EXPECT_EQ(fault("[format]\ntool = \"clang-tidy\"\n"),
              "scrap.toml:5:8: error: format.tool: unsupported tool; expected one of \"clang-format\"");
    EXPECT_EQ(fault("[check]\ntool = \"clang-format\"\n"),
              "scrap.toml:5:8: error: check.tool: unsupported tool; expected one of \"clang-tidy\"");
    EXPECT_EQ(fault("[format]\ntool = 1\n"), "scrap.toml:5:8: error: format.tool: must be a string");
    EXPECT_EQ(fault("[format]\nstyle = [\"llvm\"]\n"), "scrap.toml:5:9: error: format.style: must be a string");
    EXPECT_EQ(fault("[check]\nchecks = \"\"\n"), "scrap.toml:5:10: error: check.checks: must not be empty");
    EXPECT_EQ(fault("[format]\nstyle = \"\"\n"), "scrap.toml:5:9: error: format.style: must not be empty");
}

/**
 * A missing [package] table is reported against the file, since there is no
 * position in it to point at.
 */
TEST(ManifestParserTest, ReportsMissingPackageTable)
{
    constexpr std::string_view text = "[[bin]]\nname = \"a\"\nsrc = \"src/main.cpp\"\n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "package");
    EXPECT_FALSE(manifest.error().position.has_value());
    EXPECT_EQ(describe(manifest.error()), "scrap.toml: error: package: required table is missing");
}

/**
 * A missing required key points at the table it belongs to.
 */
TEST(ManifestParserTest, ReportsMissingRequiredKeyAtItsTable)
{
    constexpr std::string_view text = "[package]\nversion = \"0.1.0\"\n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "package.name");
    ASSERT_TRUE(manifest.error().position.has_value());
    EXPECT_EQ(manifest.error().position->line, 1);
    EXPECT_EQ(manifest.error().position->column, 1);
    EXPECT_EQ(describe(manifest.error()), "scrap.toml:1:1: error: package.name: required key is missing");
}

/**
 * A value of the wrong type points at the value itself.
 */
TEST(ManifestParserTest, ReportsWrongTypeAtTheValue)
{
    constexpr std::string_view text = "[package]\nname = \"a\"\nversion = 1\n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "package.version");
    ASSERT_TRUE(manifest.error().position.has_value());
    EXPECT_EQ(manifest.error().position->line, 3);
    EXPECT_EQ(manifest.error().position->column, 11);
    EXPECT_EQ(describe(manifest.error()), "scrap.toml:3:11: error: package.version: must be a string");
}

/**
 * An empty required value is rejected rather than accepted as a name.
 */
TEST(ManifestParserTest, ReportsEmptyRequiredValue)
{
    constexpr std::string_view text = "[package]\nname = \"\"\nversion = \"0.1.0\"\n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "package.name");
    EXPECT_EQ(manifest.error().message, "must not be empty");
}

/**
 * A syntax error carries the position the parser stopped at and no key.
 */
TEST(ManifestParserTest, ReportsSyntaxErrorWithPosition)
{
    constexpr std::string_view text = "[package]\nname = \n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_TRUE(manifest.error().key.empty());
    ASSERT_TRUE(manifest.error().position.has_value());
    EXPECT_EQ(manifest.error().position->line, 2);
    // The exact column is toml++'s to decide; what this pins is that a real
    // position is carried through rather than a default-constructed one.
    EXPECT_GT(manifest.error().position->column, 0);
    EXPECT_FALSE(manifest.error().message.empty());
}

/**
 * A target entry missing its entry point is reported against that entry.
 */
TEST(ManifestParserTest, ReportsTargetEntryMissingSource)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "my-app"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bin.src");
    EXPECT_EQ(manifest.error().message, "required key is missing");
}

/**
 * A [bin] table where an array of tables is expected is reported as such.
 */
TEST(ManifestParserTest, ReportsTargetDeclarationOfWrongShape)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[bin]
name = "my-app"
src = "src/main.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bin");
    EXPECT_EQ(manifest.error().message, "must be an array of tables");
}

/**
 * loadManifest reads the file from disk.
 */
TEST(ManifestParserTest, LoadsManifestFromDisk)
{
    const TempDirectory temp;
    const auto file = temp.writeFile(ManifestName, "[package]\nname = \"disk-app\"\nversion = \"0.2.0\"\n");

    const auto manifest = loadManifest(file);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_EQ(manifest->package.name, "disk-app");
    EXPECT_EQ(manifest->package.version, "0.2.0");
}

/**
 * A manifest that cannot be opened is reported without inventing a position.
 */
TEST(ManifestParserTest, ReportsManifestThatCannotBeOpened)
{
    const TempDirectory temp;
    const auto missing = temp.path() / ManifestName;

    const auto manifest = loadManifest(missing);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_FALSE(manifest.error().position.has_value());
    EXPECT_TRUE(manifest.error().key.empty());
    EXPECT_EQ(manifest.error().message, "cannot open the manifest");
    EXPECT_EQ(manifest.error().kind, ManifestErrorKind::Unreadable);
    EXPECT_EQ(manifest.error().file, missing);
}

/**
 * The package name is read alone: nothing else the manifest holds, known to
 * this version or not, is checked.
 */
TEST(ManifestParserTest, ReadsThePackageNameAlone)
{
    const auto name = parsePackageName("[package]\nname = \"up\"\nstd = \"99\"\nnewer = 1\n\n[newer-table]\nkey = 1\n\n[[bin]]\nname = \"a/b\"\n", ManifestName);

    ASSERT_TRUE(name.has_value()) << describe(name.error());
    EXPECT_EQ(*name, "up");
}

/**
 * What the package name needs is still checked: the text is TOML, and its
 * [package] table has a string name.
 */
TEST(ManifestParserTest, ReportsAPackageNameThatCannotBeRead)
{
    const auto fault = [](std::string_view text) {
        const auto name = parsePackageName(text, ManifestName);
        return name.has_value() ? std::string{ "no error" } : describe(name.error());
    };

    EXPECT_EQ(fault("[package\n"), describe(parseManifest("[package\n", ManifestName).error()));
    EXPECT_EQ(fault("name = \"up\"\n"), "scrap.toml: error: package: required table is missing");
    EXPECT_EQ(fault("package = 1\n"), "scrap.toml:1:11: error: package: must be a table");
    EXPECT_EQ(fault("[package]\nversion = \"0.1.0\"\n"), "scrap.toml:1:1: error: package.name: required key is missing");
}

/**
 * loadPackageName reads the file from disk, and reports one that cannot be
 * opened.
 */
TEST(ManifestParserTest, LoadsThePackageNameFromDisk)
{
    const TempDirectory temp;
    const auto file = temp.writeFile(ManifestName, "[package]\nname = \"disk-app\"\n");

    const auto name = loadPackageName(file);
    const auto missing = loadPackageName(temp.path() / "other" / ManifestName);

    ASSERT_TRUE(name.has_value()) << describe(name.error());
    EXPECT_EQ(*name, "disk-app");
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error().message, "cannot open the manifest");
    EXPECT_EQ(missing.error().kind, ManifestErrorKind::Unreadable);
}

/**
 * describe() renders the file, the position when known, the severity, and the key.
 */
TEST(ManifestParserTest, DescribeRendersWhatIsKnown)
{
    const ManifestError withEverything{
        .file = "scrap.toml", .position = SourcePosition{ .line = 4, .column = 9 }, .key = "bin.name", .message = "must be a string"
    };
    EXPECT_EQ(describe(withEverything), "scrap.toml:4:9: error: bin.name: must be a string");

    const ManifestError withoutKey{
        .file = "scrap.toml", .position = SourcePosition{ .line = 2, .column = 1 }, .key = {}, .message = "unexpected token"
    };
    EXPECT_EQ(describe(withoutKey), "scrap.toml:2:1: error: unexpected token");

    const ManifestError fileOnly{ .file = "a/scrap.toml", .position = std::nullopt, .key = {}, .message = "cannot open the manifest" };
    EXPECT_EQ(describe(fileOnly), "a/scrap.toml: error: cannot open the manifest");
}

/**
 * A mistyped table name is reported rather than ignored. Ignoring it would
 * turn a typo into silence, since a manifest missing its declarations is
 * indistinguishable from one that never had any.
 */
TEST(ManifestParserTest, RejectsUnknownTopLevelKey)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bins]]
name = "my-app"
src = "src/main.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bins");
    EXPECT_NE(manifest.error().message.find("unknown key"), std::string::npos);
    EXPECT_NE(manifest.error().message.find("bin"), std::string::npos);
}

/**
 * Declaring targets is recorded even when the declaration is empty, because
 * "this project builds nothing" is a different statement from declaring
 * nothing at all.
 */
TEST(ManifestParserTest, RecordsAnEmptyTargetDeclaration)
{
    // bin must precede the [package] header to be a top-level key: anything
    // written after it belongs to that table instead.
    constexpr std::string_view text = R"(
bin = []

[package]
name = "my-app"
version = "0.1.0"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(manifest->targets.empty());
    EXPECT_TRUE(manifest->declaresTargets);
}

/**
 * A declaration that does list targets is recorded the same way.
 */
TEST(ManifestParserTest, RecordsThatTargetsWereDeclared)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "my-app"
src = "src/main.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(manifest->declaresTargets);
}

/**
 * An absolute entry point is rejected: joining it onto the project root would
 * discard the root entirely.
 */
TEST(ManifestParserTest, RejectsAbsoluteEntryPoint)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "my-app"
src = "/etc/passwd"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bin.src");
    EXPECT_EQ(manifest.error().message, "must be relative to the project root");
    EXPECT_TRUE(manifest.error().position.has_value());
}

/**
 * An entry point that climbs out of the project is rejected too.
 */
TEST(ManifestParserTest, RejectsEntryPointLeavingTheProject)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "my-app"
src = "../../outside.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bin.src");
    EXPECT_EQ(manifest.error().message, "must not leave the project root");
}

/**
 * A target name reaches disk as the last component of an output path, so one
 * carrying a separator is rejected.
 */
TEST(ManifestParserTest, RejectsTargetNameWithPathSeparator)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "../../evil"
src = "src/main.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bin.name");
    EXPECT_EQ(manifest.error().message, "must not contain a path separator");
}

/**
 * The package name is held to the same rule, since it becomes the artifact
 * name when no target is declared.
 */
TEST(ManifestParserTest, RejectsPackageNameWithPathSeparator)
{
    constexpr std::string_view text = "[package]\nname = \"../../evil\"\nversion = \"0.1.0\"\n";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "package.name");
    EXPECT_EQ(manifest.error().message, "must not contain a path separator");
}

/**
 * Two targets of the same name would collide on one output path.
 */
TEST(ManifestParserTest, RejectsDuplicateTargetNames)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "x"
src = "src/a.cpp"

[[bin]]
name = "x"
src = "src/b.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bin.name");
    EXPECT_EQ(manifest.error().message, "duplicate target name");
    ASSERT_TRUE(manifest.error().position.has_value());
    EXPECT_EQ(manifest.error().position->line, 11);
}

/**
 * The collision is caught across kinds as well, not only within one array.
 */
TEST(ManifestParserTest, RejectsDuplicateNameAcrossKinds)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "z"
src = "src/a.cpp"

[[lib]]
name = "z"
src = "src/b.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "lib.name");
    EXPECT_EQ(manifest.error().message, "duplicate target name");
}

/**
 * An empty manifest is a readable file, so it reaches the parser and is
 * reported for what it lacks rather than as a read failure.
 */
TEST(ManifestParserTest, LoadsAnEmptyManifestAsAMissingPackage)
{
    const TempDirectory temp;
    const auto file = temp.writeFile(ManifestName, "");

    const auto manifest = loadManifest(file);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "package");
    EXPECT_EQ(manifest.error().message, "required table is missing");
    EXPECT_EQ(manifest.error().kind, ManifestErrorKind::Invalid);
}

/**
 * A directory named scrap.toml opens as a stream on some platforms and then
 * yields nothing, which would otherwise be indistinguishable from an empty
 * manifest and reported as a missing [package].
 */
TEST(ManifestParserTest, ReportsAManifestThatIsADirectory)
{
    const TempDirectory temp;
    const auto decoy = temp.makeDirectory(ManifestName);

    const auto manifest = loadManifest(decoy);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().message, "cannot open the manifest");
    EXPECT_EQ(manifest.error().kind, ManifestErrorKind::Unreadable);
    EXPECT_FALSE(manifest.error().position.has_value());
}

/**
 * A declaration written below the [package] header lands inside that table
 * rather than at the top level, which is a mistake easy to make and
 * impossible to see in the result. It is reported where it was written.
 */
TEST(ManifestParserTest, RejectsATargetDeclarationNestedInPackage)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"
bin = []
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "package.bin");
    EXPECT_NE(manifest.error().message.find("unknown key"), std::string::npos);
}

/**
 * A mistyped key inside a target entry is reported too, rather than leaving
 * the entry looking like it is missing a required key it actually has.
 */
TEST(ManifestParserTest, RejectsUnknownKeyInATargetEntry)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "my-app"
source = "src/main.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bin.source");
    EXPECT_NE(manifest.error().message.find("unknown key"), std::string::npos);
}

/**
 * A target's own settings and a library's public ones are read in the order
 * they are written.
 */
TEST(ManifestParserTest, ReadsTheSettingsOfATarget)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "app"
src = "src/main.cpp"
include-dirs = ["gen", "third/include"]
defines = ["B=2", "A"]
compile-flags = ["-Werror"]
c-compile-flags = ["-Wstrict-prototypes"]
cpp-compile-flags = ["-Wold-style-cast"]
link-flags = ["-lm"]

[[lib]]
name = "core"
include-dirs = ["src"]
compile-flags = ["-fno-rtti"]
cpp-compile-flags = ["-Wnon-virtual-dtor"]

[lib.public]
defines = ["CORE_SHARED"]
c-compile-flags = ["-DCORE_C"]
link-flags = ["-pthread"]
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    ASSERT_EQ(manifest->targets.size(), 2);
    const TargetSettings& app = manifest->targets[0].settings;
    EXPECT_EQ(app.includeDirectories, (std::vector<std::filesystem::path>{ "gen", "third/include" }));
    EXPECT_EQ(app.defines, (std::vector<std::string>{ "B=2", "A" }));
    EXPECT_EQ(app.compileFlags, (std::vector<std::string>{ "-Werror" }));
    EXPECT_EQ(app.cCompileFlags, (std::vector<std::string>{ "-Wstrict-prototypes" }));
    EXPECT_EQ(app.cxxCompileFlags, (std::vector<std::string>{ "-Wold-style-cast" }));
    EXPECT_EQ(app.linkFlags, (std::vector<std::string>{ "-lm" }));

    const Target& core = manifest->targets[1];
    EXPECT_EQ(core.settings.includeDirectories, (std::vector<std::filesystem::path>{ "src" }));
    EXPECT_EQ(core.settings.compileFlags, (std::vector<std::string>{ "-fno-rtti" }));
    EXPECT_EQ(core.settings.cxxCompileFlags, (std::vector<std::string>{ "-Wnon-virtual-dtor" }));
    EXPECT_TRUE(core.settings.cCompileFlags.empty());
    EXPECT_TRUE(core.settings.defines.empty());
    EXPECT_EQ(core.publicSettings.defines, (std::vector<std::string>{ "CORE_SHARED" }));
    EXPECT_EQ(core.publicSettings.linkFlags, (std::vector<std::string>{ "-pthread" }));
    EXPECT_EQ(core.publicSettings.cCompileFlags, (std::vector<std::string>{ "-DCORE_C" }));
    EXPECT_TRUE(core.publicSettings.includeDirectories.empty());
}

/**
 * An empty list of settings is the same as writing none.
 */
TEST(ManifestParserTest, ReadsAnEmptyListOfSettingsAsNone)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "app"
src = "src/main.cpp"
defines = []
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_TRUE(manifest.has_value());
    EXPECT_TRUE(manifest->targets[0].settings.defines.empty());
}

/**
 * A setting written as a single string, or holding something other than
 * strings, is reported at what is wrong.
 */
TEST(ManifestParserTest, ReportsASettingThatIsNotAnArrayOfStrings)
{
    constexpr std::string_view notAnArray = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                            "[[bin]]\nname = \"a\"\nsrc = \"main.cpp\"\ndefines = \"FOO\"\n";
    const auto single = parseManifest(notAnArray, ManifestName);
    ASSERT_FALSE(single.has_value());
    EXPECT_EQ(describe(single.error()), "scrap.toml:7:11: error: bin.defines: must be an array of strings");

    constexpr std::string_view notAString = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                            "[[bin]]\nname = \"a\"\nsrc = \"main.cpp\"\ncompile-flags = [\"-g\", 1]\n";
    const auto number = parseManifest(notAString, ManifestName);
    ASSERT_FALSE(number.has_value());
    EXPECT_EQ(describe(number.error()), "scrap.toml:7:24: error: bin.compile-flags: must be an array of strings");

    constexpr std::string_view cxxNotAnArray = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                               "[[bin]]\nname = \"a\"\nsrc = \"main.cpp\"\ncpp-compile-flags = \"-g\"\n";
    const auto cxx = parseManifest(cxxNotAnArray, ManifestName);
    ASSERT_FALSE(cxx.has_value());
    EXPECT_EQ(describe(cxx.error()), "scrap.toml:7:21: error: bin.cpp-compile-flags: must be an array of strings");

    constexpr std::string_view cNotAnArray = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                             "[[bin]]\nname = \"a\"\nsrc = \"main.cpp\"\nc-compile-flags = \"-g\"\n";
    const auto c = parseManifest(cNotAnArray, ManifestName);
    ASSERT_FALSE(c.has_value());
    EXPECT_EQ(describe(c.error()), "scrap.toml:7:19: error: bin.c-compile-flags: must be an array of strings");
}

/**
 * A target that holds a key it does not take is told every key it takes.
 */
TEST(ManifestParserTest, ReportsAnUnknownKeyOfATargetWithEveryKeyItTakes)
{
    constexpr std::string_view executable = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                            "[[bin]]\nname = \"a\"\nsrc = \"main.cpp\"\nflags = []\n";
    const auto bin = parseManifest(executable, ManifestName);
    ASSERT_FALSE(bin.has_value());
    EXPECT_EQ(bin.error().message, "unknown key; expected one of name src include-dirs defines compile-flags c-compile-flags cpp-compile-flags link-flags");

    constexpr std::string_view library = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                         "[[lib]]\nname = \"a\"\nflags = []\n";
    const auto lib = parseManifest(library, ManifestName);
    ASSERT_FALSE(lib.has_value());
    EXPECT_EQ(lib.error().message, "unknown key; expected one of name src include-dirs defines compile-flags c-compile-flags cpp-compile-flags public");
}

/**
 * An empty string among the settings is reported rather than passed on.
 */
TEST(ManifestParserTest, ReportsAnEmptySetting)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[lib]]
name = "core"

[lib.public]
link-flags = ["-pthread", ""]
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "lib.public.link-flags");
    EXPECT_EQ(manifest.error().message, "must not be empty");
}

/**
 * An include directory is held to the rule src follows: relative to the
 * project root and inside it.
 */
TEST(ManifestParserTest, ReportsAnIncludeDirectoryOutsideTheProject)
{
    constexpr std::string_view absolute = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                          "[[bin]]\nname = \"a\"\nsrc = \"main.cpp\"\ninclude-dirs = [\"/usr/include\"]\n";
    const auto rooted = parseManifest(absolute, ManifestName);
    ASSERT_FALSE(rooted.has_value());
    EXPECT_EQ(rooted.error().key, "bin.include-dirs");
    EXPECT_EQ(rooted.error().message, "must be relative to the project root");

    constexpr std::string_view leaving = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                         "[[lib]]\nname = \"a\"\n[lib.public]\ninclude-dirs = [\"include/../..\"]\n";
    const auto outside = parseManifest(leaving, ManifestName);
    ASSERT_FALSE(outside.has_value());
    EXPECT_EQ(outside.error().key, "lib.public.include-dirs");
    EXPECT_EQ(outside.error().message, "must not leave the project root");
}

/**
 * A public table on an executable is reported with the reason, since public
 * is a key a library takes.
 */
TEST(ManifestParserTest, ReportsAPublicTableOnAnExecutable)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "app"
src = "src/main.cpp"

[bin.public]
defines = ["FOO"]
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(manifest.error().key, "bin.public");
    EXPECT_EQ(manifest.error().message, "nothing uses an executable; write these settings directly in [[bin]]");
}

/**
 * link-flags directly under a library are reported, since a static library
 * is not linked.
 */
TEST(ManifestParserTest, ReportsLinkFlagsALibraryKeepsToItself)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[lib]]
name = "core"
link-flags = ["-pthread"]
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(describe(manifest.error()), "scrap.toml:8:14: error: lib.link-flags: a static library is not linked; write it under lib.public");
}

/**
 * The public table takes the settings and nothing else, and must be a table.
 */
TEST(ManifestParserTest, ReportsAPublicTableOfWrongShapeOrKey)
{
    constexpr std::string_view unknown = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                         "[[lib]]\nname = \"a\"\n[lib.public]\nname = \"b\"\n";
    const auto withName = parseManifest(unknown, ManifestName);
    ASSERT_FALSE(withName.has_value());
    EXPECT_EQ(withName.error().key, "lib.public.name");
    EXPECT_EQ(withName.error().message, "unknown key; expected one of include-dirs defines compile-flags c-compile-flags cpp-compile-flags link-flags");

    constexpr std::string_view notATable = "[package]\nname = \"a\"\nversion = \"0.1.0\"\n"
                                           "[[lib]]\nname = \"a\"\npublic = [\"-pthread\"]\n";
    const auto array = parseManifest(notATable, ManifestName);
    ASSERT_FALSE(array.has_value());
    EXPECT_EQ(array.error().key, "lib.public");
    EXPECT_EQ(array.error().message, "must be a table");
}

/**
 * A library cannot add a file that is already an executable's entry point,
 * however the path is spelled.
 */
TEST(ManifestParserTest, ReportsALibrarySourceThatIsAnEntryPoint)
{
    constexpr std::string_view text = R"(
[package]
name = "my-app"
version = "0.1.0"

[[bin]]
name = "app"
src = "src/main.cpp"

[[lib]]
name = "core"
src = "./src/main.cpp"
)";

    const auto manifest = parseManifest(text, ManifestName);

    ASSERT_FALSE(manifest.has_value());
    EXPECT_EQ(describe(manifest.error()), "scrap.toml:12:7: error: lib.src: already the entry point of the executable 'app'");
}
