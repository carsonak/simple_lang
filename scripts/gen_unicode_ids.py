#!/usr/bin/env python3
"""Writes lib/lexer/unicode_ids.inc, the tables about characters in names.

They decide which characters may stand in a name (UAX #31), which ones a name in NFC
cannot hold, and the script of each letter.

Run it with the Python whose Unicode version the specification names:

    python3 scripts/gen_unicode_ids.py > lib/lexer/unicode_ids.inc

Python's identifiers follow UAX #31 (XID_Start and XID_Continue), so its
str.isidentifier() gives the two classes. The script of a letter is the first
word of its Unicode name, which separates Latin, Greek, Cyrillic and the
others well enough to warn about names that mix them.
"""

import sys
import unicodedata

LIMIT = 0x110000


def ranges(test):
    """Groups the code points above ASCII for which test holds."""
    out, start = [], None
    for cp in range(0x80, LIMIT):
        if test(cp):
            if start is None:
                start = cp
        elif start is not None:
            out.append((start, cp - 1))
            start = None

    if start is not None:
        out.append((start, LIMIT - 1))

    return out


def is_start(cp):
    """Whether a name can start with the character."""
    return chr(cp).isidentifier()


def is_continue(cp):
    """Whether a name can go on with the character."""
    return ("a" + chr(cp)).isidentifier()


def nfc_no(cp):
    """Characters that never appear in text in NFC."""
    c = chr(cp)
    return is_continue(cp) and unicodedata.normalize("NFC", c) != c


# Scripts by the first word of the name, for letters only.
SCRIPTS = (
    "LATIN",
    "GREEK",
    "CYRILLIC",
    "ARMENIAN",
    "HEBREW",
    "ARABIC",
    "DEVANAGARI",
    "BENGALI",
    "THAI",
    "GEORGIAN",
    "HANGUL",
    "HIRAGANA",
    "KATAKANA",
    "CJK",
    "ETHIOPIC",
    "TAMIL",
    "KHMER",
    "MONGOLIAN",
)


def script(cp):
    """Number of a letter's script in SCRIPTS from 1, or 0."""
    if not unicodedata.category(chr(cp)).startswith("L"):
        return 0

    word = unicodedata.name(chr(cp), "").split(" ")[0]
    return SCRIPTS.index(word) + 1 if word in SCRIPTS else 0


def script_ranges():
    """Groups the code points above ASCII by script."""
    out, start, current = [], None, 0
    for cp in range(0x80, LIMIT):
        s = script(cp) if is_continue(cp) else 0
        if s != current:
            if current:
                out.append((start, cp - 1, current))

            start, current = cp, s

    if current:
        out.append((start, LIMIT - 1, current))

    return out


def compose_pairs():
    """Pairs of a character and a mark that NFC joins into one, with what they become.

    Read from the canonical decompositions of the characters that NFC keeps.
    """
    pairs = []
    for cp in range(0x80, LIMIT):
        c = chr(cp)
        d = unicodedata.decomposition(c)
        if not d or d.startswith("<") or unicodedata.normalize("NFC", c) != c:
            continue

        parts = [int(x, 16) for x in d.split()]
        if len(parts) == 2:
            pairs.append((parts[0], parts[1], cp))

    return sorted(pairs)


def table(name, rows, width):
    """Prints a C++ array of rows with `width` numbers each."""
    print(f"constexpr std::array<std::array<char32_t, {width}>, {len(rows)}> {name}{{{{")
    for row in rows:
        print("    {" + ", ".join(f"0x{v:X}" for v in row) + "},")

    print("}};")


def main():
    """Prints the whole file."""
    print(
        f"// Written by scripts/gen_unicode_ids.py from Unicode "
        f"{unicodedata.unidata_version}. Do not edit."
    )
    print(f'constexpr std::string_view kUnicodeVersion = "{unicodedata.unidata_version}";')
    table("kIdStart", ranges(is_start), 2)
    table("kIdContinue", ranges(is_continue), 2)
    table("kNotNfc", ranges(nfc_no), 2)
    table("kJoining", compose_pairs(), 3)
    table("kScripts", script_ranges(), 3)
    print(f"constexpr std::array<std::string_view, {len(SCRIPTS) + 1}> kScriptNames{{")
    print('    "", ' + ", ".join(f'"{s.capitalize()}"' for s in SCRIPTS) + "};")


if __name__ == "__main__":
    sys.exit(main())
