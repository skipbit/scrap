#include "project/DefaultTemplate.h"

#include "project/ProjectCreator.h"
#include "project/ProjectLocator.h"
#include "project/TemplateFile.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scrap::Project {

namespace {

constexpr std::string_view MainSource = "#include <iostream>\n"
                                        "\n"
                                        "int main()\n"
                                        "{\n"
                                        "    std::cout << \"Hello, world!\\n\";\n"
                                        "}\n";

// The style scrap and dross are written in at this release, with the
// project's own headers in the group of its name.
constexpr std::string_view FormatStyleBeforeName = R"yaml(# C++ formatting configuration
# Based on WebKit style with project-specific adjustments

BasedOnStyle: WebKit

# Basic formatting
Language: Cpp
IndentWidth: 4
TabWidth: 4
UseTab: Never
# No column limit, as in WebKit: clang-format never rewraps a line to fit a
# width, so a line break put there on purpose survives. It is not a promise to
# leave every line alone - an enum body and a template header are still split
ColumnLimit: 0

# Braces are required on control statements (WebKit allows them to be omitted)
AllowShortBlocksOnASingleLine: Never  # WebKit: Empty
AllowShortFunctionsOnASingleLine: None  # WebKit: All
AllowShortLambdasOnASingleLine: None  # WebKit: All
InsertBraces: true  # WebKit: false

# Indent a lambda body from the outer scope, so later arguments can sit on the closing line
LambdaBodyIndentation: OuterScope  # WebKit: Signature

# else and catch go on the same line as the closing brace (same as WebKit)
BreakBeforeBraces: Custom
BraceWrapping:
  AfterClass: false
  AfterControlStatement: Never  # The { of a control statement stays on the same line
  AfterEnum: false
  AfterFunction: true  # The { of a function goes on a new line
  AfterNamespace: false
  AfterStruct: false
  AfterUnion: false
  AfterExternBlock: false
  BeforeCatch: false
  BeforeElse: false
  BeforeLambdaBody: false
  BeforeWhile: false
  IndentBraces: false
  SplitEmptyFunction: true  # Split an empty body too; folded onto one line the function boundary is hard to read
  SplitEmptyRecord: true
  SplitEmptyNamespace: true

# Put a space after logical not (WebKit does not)
SpaceAfterLogicalNot: true

# Keep the brace of a braced list against the name (WebKit puts a space there)
SpaceBeforeCpp11BracedList: false

# Line up a wrapped argument list under the first argument, and a wrapped
# expression under its first operand (WebKit indents them by a fixed step)
AlignAfterOpenBracket: Align
AlignOperands: Align

# When an argument list has to wrap, give each argument its own line rather
# than filling the width (WebKit fills)
BinPackArguments: false
BinPackParameters: false

# Rebuild the include groups, separated by a blank line: the file's own header,
# then the rest of this project, then the test frameworks gtest and gmock, then
# the standard library and everything else. Priority 0 is the file's own header and clang-format
# assigns it from IncludeIsMainRegex
IncludeBlocks: Regroup  # WebKit: Preserve
IncludeCategories:
  - Regex: '^"'
    Priority: 1
  - Regex: '^<)yaml";

constexpr std::string_view FormatStyleAfterName = R"yaml(/'
    Priority: 1
  - Regex: '^<(gtest|gmock)/'
    Priority: 2
  - Regex: '.*'
    Priority: 3

# Do not indent the contents of a namespace (WebKit: Inner)
NamespaceIndentation: None

# Annotate the closing brace of a namespace (WebKit: false)
FixNamespaceComments: true

# Align trailing comments, two spaces away from the code (WebKit: Never and 1)
AlignTrailingComments:
  Kind: Always
  OverEmptyLines: 0
SpacesBeforeTrailingComments: 2

# Always lay out an enum body one constant per line (WebKit folds short ones)
AllowShortEnumsOnASingleLine: false
)yaml";

// The checks clang-tidy enabled by default up to version 21; from 22 it
// enables none without a configuration. Which headers it reports by default
// also changed, so those of the project are named.
constexpr std::string_view AnalysisConfiguration = "Checks: 'clang-diagnostic-*,clang-analyzer-*'\n"
                                                   "HeaderFilterRegex: '^(src|include)/'\n";

}  // anonymous namespace

/**
 * The name is written into the manifest and the .clang-format as it is, which
 * holds because a valid project name carries only letters, digits, '-' and
 * '_', none of which a TOML string escapes or a regular expression reads as
 * more than itself. A name that fails that rule gets no files, so the rule is
 * kept where the manifest is written and not only by the caller's order.
 */
std::vector<TemplateFile> defaultTemplateFiles(std::string_view projectName)
{
    if (! isValidProjectName(projectName)) {
        return {};
    }

    std::string manifest = "[package]\nname = \"";
    manifest += projectName;
    manifest += "\"\nversion = \"0.1.0\"\nstd = \"23\"\n";

    std::vector<TemplateFile> files;
    files.push_back(TemplateFile{ .path = std::filesystem::path{ ManifestFileName }, .content = std::move(manifest) });
    files.push_back(TemplateFile{ .path = "src/main.cpp", .content = std::string{ MainSource } });

    std::string formatStyle{ FormatStyleBeforeName };
    formatStyle += projectName;
    formatStyle += FormatStyleAfterName;
    files.push_back(TemplateFile{ .path = ".clang-format", .content = std::move(formatStyle) });
    files.push_back(TemplateFile{ .path = ".clang-tidy", .content = std::string{ AnalysisConfiguration } });
    return files;
}

}  // namespace scrap::Project
