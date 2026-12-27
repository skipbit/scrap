#!/usr/bin/env python3
"""Writes src/command/CharacterWidthRanges.h from the Unicode Character Database.

  scripts/character-widths.py

Run it after changing UNICODE_VERSION, then update licenses/Unicode.txt from
https://www.unicode.org/license.txt.
"""

import pathlib
import urllib.request

UNICODE_VERSION = "17.0.0"
DATABASE = f"https://www.unicode.org/Public/{UNICODE_VERSION}/ucd"
OUTPUT = pathlib.Path(__file__).resolve().parent.parent / "src/command/CharacterWidthRanges.h"

SOFT_HYPHEN = 0x00AD
# The vowels and final consonants a terminal draws into the Hangul syllable
# their leading consonant starts.
HANGUL_JOINING = [(0x1160, 0x11FF), (0xD7B0, 0xD7FF)]

HEADER = """#pragma once

#include <array>

namespace scrap::Command {{

// Written by scripts/character-widths.py from the data of Unicode {version},
// whose license is licenses/Unicode.txt.

/**
 * @brief The characters from @p first to @p last.
 */
struct CharacterRange {{
    char32_t first;
    char32_t last;
}};

/// Characters drawn over the one before them.
inline constexpr auto ZeroWidthRanges = std::to_array<CharacterRange>({{
{zero}
}});

/// Characters drawn over two columns.
inline constexpr auto DoubleWidthRanges = std::to_array<CharacterRange>({{
{double}
}});

}}  // namespace scrap::Command
"""


def characters_with(file, values):
    """The characters that FILE of the database gives one of VALUES."""
    with urllib.request.urlopen(f"{DATABASE}/{file}") as response:
        lines = response.read().decode("utf-8").splitlines()
    found = set()
    for line in lines:
        fields = [field.strip() for field in line.split("#")[0].split(";")]
        if len(fields) < 2 or fields[1] not in values:
            continue
        first, _, last = fields[0].partition("..")
        found.update(range(int(first, 16), int(last or first, 16) + 1))
    return found


def ranges_of(characters, unassigned):
    """CHARACTERS as ranges, each running on over UNASSIGNED ones."""
    ranges = []
    for character in sorted(characters):
        if ranges and all(between in unassigned for between in range(ranges[-1][1] + 1, character)):
            ranges[-1][1] = character
        else:
            ranges.append([character, character])
    return ranges


def as_code(ranges):
    return "\n".join(f"    {{ .first = 0x{first:04X}, .last = 0x{last:04X} }}," for first, last in ranges)


def main():
    category = "extracted/DerivedGeneralCategory.txt"
    unassigned = characters_with(category, {"Cn"})
    zero = characters_with(category, {"Mn", "Me", "Cf"})
    zero -= characters_with("PropList.txt", {"Prepended_Concatenation_Mark"})
    zero.discard(SOFT_HYPHEN)
    for first, last in HANGUL_JOINING:
        zero.update(range(first, last + 1))
    double = characters_with("EastAsianWidth.txt", {"W", "F"}) - zero
    OUTPUT.write_text(
        HEADER.format(
            version=UNICODE_VERSION,
            zero=as_code(ranges_of(zero, unassigned)),
            double=as_code(ranges_of(double, unassigned)),
        ),
        encoding="ascii",
    )


if __name__ == "__main__":
    main()
