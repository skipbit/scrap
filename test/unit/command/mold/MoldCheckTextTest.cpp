#include "command/mold/MoldCheckText.h"

#include "mold/MoldCheck.h"
#include "project/ManifestError.h"

#include <gtest/gtest.h>

#include <optional>

namespace scrap::Command {

namespace {

/**
 * A result with an error at a line and one about a whole file.
 */
Mold::MoldCheckResult withErrors()
{
    return Mold::MoldCheckResult{ .checked = 2,
                                  .errors = { Project::ManifestError{ .file = "a/1/mold.toml", .position = Project::SourcePosition{ .line = 3, .column = 7 }, .key = "lib.src", .message = "is \"bad\"" },
                                              Project::ManifestError{ .file = "b/1/mold.toml", .position = std::nullopt, .key = {}, .message = "cannot open the mold" } } };
}

}  // namespace

TEST(MoldCheckTextTest, RenderMoldCheck_CountsWhatPassed)
{
    EXPECT_EQ(renderMoldCheck(Mold::MoldCheckResult{ .checked = 1, .errors = {} }), "     Checked 1 mold\n");
    EXPECT_EQ(renderMoldCheck(Mold::MoldCheckResult{ .checked = 2, .errors = {} }), "     Checked 2 molds\n");
}

TEST(MoldCheckTextTest, RenderMoldCheck_ListsEveryError)
{
    EXPECT_EQ(renderMoldCheck(withErrors()),
              "a/1/mold.toml:3:7: error: lib.src: is \"bad\"\n"
              "b/1/mold.toml: error: cannot open the mold\n"
              "error: 2 problems in 2 molds\n");
}

TEST(MoldCheckTextTest, RenderMoldCheck_CountsNothingWhenNothingWasChecked)
{
    const Mold::MoldCheckResult result{ .checked = 0, .errors = { Project::ManifestError{ .file = "a", .position = std::nullopt, .key = {}, .message = "does not exist" } } };

    EXPECT_EQ(renderMoldCheck(result), "a: error: does not exist\n");
}

TEST(MoldCheckTextTest, RenderMoldCheckAsJson_KeepsTheShape)
{
    EXPECT_EQ(renderMoldCheckAsJson(withErrors()), R"({
  "version": 1,
  "checked": 2,
  "errors": [
    {
      "file": "a/1/mold.toml",
      "line": 3,
      "column": 7,
      "key": "lib.src",
      "message": "is \"bad\""
    },
    {
      "file": "b/1/mold.toml",
      "line": null,
      "column": null,
      "key": null,
      "message": "cannot open the mold"
    }
  ]
}
)");
}

TEST(MoldCheckTextTest, RenderMoldCheckAsJson_HasAnEmptyListWhenAllPassed)
{
    EXPECT_EQ(renderMoldCheckAsJson(Mold::MoldCheckResult{ .checked = 3, .errors = {} }), R"({
  "version": 1,
  "checked": 3,
  "errors": []
}
)");
}

}  // namespace scrap::Command
