#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Each way a name or a number in memory can fail has its own message, and the
emulator goes on after it. The lookups in Python's rp6502.Symbols give the same
values and messages as the emulator's."""

import sys

import rp6502

# Lookups in adventure.elf, as (form, name, message): "" is a name alone.
# The emulator fails each with the message, as Python's KeyError does.
LOOKUPS = [
    ("", "LEVELS",
     "symbol 'LEVELS' is ambiguous: src/shop.c/LEVELS src/upgrades.c/LEVELS"),
    ("", "events",
     "symbol 'events' is ambiguous: src/game.c/events src/main.c/events"),
    ("sizeof", "hit", "symbol 'hit' is ambiguous: src/game.c/hit src/sound.c/hit"),
    ("countof", "hit", "symbol 'hit' is ambiguous: src/game.c/hit src/sound.c/hit"),
    ("countof", "events", "'events' is not an array"),
    ("sizeof", "XRAM_PSG", "'XRAM_PSG' has no size"),
    ("sizeof", "main", "'main' has no size"),
    ("countof", "stdout", "'stdout' is not an array"),
    ("", "gone", "'gone' is not in the linked program"),
    ("sizeof", "nope", "symbol 'nope' is not defined"),
    ("", "both", "symbol 'both' is ambiguous: src/game.c/both"),
    ("", "L0010", "symbol 'L0010' is ambiguous"),
    ("", "XRAM_PSGG", "symbol 'XRAM_PSGG' is not defined"),
    ("", "dude.name", "symbol 'dude.name' is not defined"),
    ("", "dude_t", "symbol 'dude_t' is not defined"),
    ("", "hero", "'hero' is not in memory as it is declared"),
    ("", "foe.y", "'foe.y' is not in memory as it is declared"),
    ("", "team.x", "'team.x' is not in memory as it is declared"),
    ("", "tail", "'tail' is not in memory as it is declared"),
    ("", "hits", "'hits' is not in memory as it is declared"),
    ("", "speed", "'speed' is not in memory as it is declared"),
    ("", "never", "'never' is not in the linked program"),
    ("", "unused", "'unused' is not in the linked program"),
    ("", "player.z", "symbol 'player.z' is not defined"),
]

# The same of a path, which only Python takes.
PATHS_FAIL = [
    ("countof", "src/game.c/hit", "'src/game.c/hit' is not an array"),
    ("sizeof", "src/shop.c/nope", "symbol 'src/shop.c/nope' is not defined"),
    ("", "src/other.c/LEVELS", "symbol 'src/other.c/LEVELS' is not defined"),
]

# Lookups that work, as (form, text, value).
FOUND = [
    ("sizeof", "table", 14), ("countof", "table", 7),
    ("sizeof", "src/sound.c/hit", 8), ("countof", "src/sound.c/hit", 8),
    ("sizeof", "src/game.c/hit", 1), ("", "src/shop.c/LEVELS", 3),
    ("", "src/upgrades.c/LEVELS", 5), ("sizeof", "events", 1),
    ("", "src/game.c/events", 0x1700), ("", "src/main.c/events", 0x1701),
    ("", "table", 0x1500), ("sizeof", "both", 4), ("sizeof", "gone", 6), ("countof", "gone", 3),
    ("sizeof", "src/main.c/table", 14), ("", "src/any.c/XRAM_PSG", 0x1200),
    ("", "src/x.c/stdout", 0x1400), ("", "stdout", 0x1400),
    ("", "NEG", -20),
    ("", "dude.lives", 0x1800), ("", "dude.at.y", 0x1803), ("sizeof", "dude.at", 4),
    ("", "dude_t.at.y", 3), ("", "at_t.y", 2), ("", "dude.size", 5),
    ("", "dude_t.at.size", 4), ("", "dudes.at", 0x1811), ("", "dudes.size", 15),
    ("countof", "dudes", 3), ("", "src/game.c/dude.at.x", 0x1801),
    ("", "player.y", 0x1822), ("", "blip", 0x1840), ("", "hero.y", 0x1860),
    ("", "foe.l", 0x1875), ("", "row", 0x1880), ("", "bits.g", 0x18D2),
    ("", "bits.w", 0x18D4), ("", "gone.size", 6),
]


def shown(form, text):
    """The lookup as a script writes it."""
    return f"{form}({text})" if form else f"({text})"


CASTLE = f"uint8($4000) = {[0x10 + i for i in range(32)]}"
CAVE = f"uint8($4000) = {[0x80 + i for i in range(32)]}"
HALL = f"uint8($4100) = {[0x40 + i for i in range(8)]}"

# The lines to send, and the message the last one fails with.
CASES = [
    (["uint8(xram(XRAM_PSGG)) = $00"], "symbol 'XRAM_PSGG' is not defined"),
    (["expect XRAM_PSG // 0"], "division by zero"),
    (["expect XRAM_PSG +"], "expected a value after '+'"),
    ([".keyboard.NOPE = 1"], "'keyboard' has no attribute 'NOPE'"),
    (["input NOPE"], "unknown key 'NOPE'"),
    # A character in single quotes is a number, and a # in it begins no comment.
    (["uint8($1000) = ['h', ' ', ')', '#', '\\''] # these", "expect uint8($1000, 5) == [104, 32, 41, 35, 39]",
      "expect uint8($1003) == '#' # this", "wait uint8($1002) == ')' within 1", "expect 'text'"],
     "expected a character, but string of length 4 found"),
    (["expect nope == '('"], "symbol 'nope' is not defined"),
    # catches: a name of the program that is taken for the machine's, and the other way.
    (["expect stdout == $1400 and .stdout != $1400 and uint8(stdout) == uint8($1400)", "stdout = \"\""],
     "cannot assign to 'stdout'"),
    (["expect mouse"], "symbol 'mouse' is not defined"),
    (["expect .table"], "invalid syntax: '.table'"),
    (["poke .mouse 1"], "expected memory, not '.mouse'"),
    (["expect crc(screenshot)"], "symbol 'screenshot' is not defined"),
    # A / divides.
    (["expect src/game.c/events"], "expected an integer, not 'float'"),
    (["expect sizeof(src/game.c/events)"], "invalid syntax: '/'"),
    (["expect address(table)"], "invalid syntax: '('"),
    (["expect sizeof(table"], "'(' was never closed"),
    (["expect 1 + sizeof( )"], "invalid syntax: ')'"),
    # A number in memory says its size, and its memory.
    (["poke $1000 1"], "invalid syntax: '$1000'"),
    (["poke table 1"], "expected memory, not 'table'"),
    (["poke uint8($1000)"], "missing required argument"),
    (["poke uint8($1000) 1 2"], "invalid syntax: '2'"),
    (["table = 1"], "cannot assign to 'table'"),
    (["uint8($1000) = 5", "poke uint8($1000) 256"], "uint8 must be in range(0, 256), not 256"),
    (["uint8($1000) = -1"], "uint8 must be in range(0, 256), not -1"),
    (["int8($1000) = 128"], "int8 must be in range(-128, 128), not 128"),
    (["int8($1000) = [127, -128]", "expect int8($1000, 2) == [127, -128]", "int8($1000) = -129"],
     "int8 must be in range(-128, 128), not -129"),
    (["poke int16($1000) -32769"], "int16 must be in range(-32768, 32768), not -32769"),
    (["uint24($1000) = $1000000"], "uint24 must be in range(0, 16777216), not 16777216"),
    (["uint64($1000) = -1"], "uint64 must be in range(0, 18446744073709551616), not -1"),
    (["int64($1000) = [2 ** 63 - 1, -2 ** 63]", "int64($1000) = 2 ** 63"],
     "int64 must be in range(-9223372036854775808, 9223372036854775808), not 9223372036854775808"),
    (["uint8($1000) = None"], "expected an integer, not 'NoneType'"),
    (["uint8($1000) = [1, [2]]"], "expected an integer, not 'list'"),
    (["uint8($1000, 3) = 1"], "expected a list of 3, not 'int'"),
    (["uint8($1000, 3) = [1, 2]"], "expected a list of 3, got 2"),
    (["uint16($1000, 2) = [1, 2]", "uint16($1000, 1) = [3]", "uint16($1000) = []",
      "expect uint16($1000, 2) == [3, 2] and uint16($1000, 0) == [] and uint16($1000, 1) == [3]",
      "uint16($1000) = [4, 65536]"], "uint16 must be in range(0, 65536), not 65536"),
    # catches: a list that is written in part
    (["uint16($1000) = [3, 2]", "poke uint16($1000) [4, 5, -1]"], "uint16 must be in range(0, 65536), not -1"),
    (["expect uint16($1000, 2) == [3, 2]"], None),
    (["uint16($FFFF) = 1"], "memory out of range: 2 bytes at $FFFF"),
    (["uint16(-1) = 1"], "address must be in range(0, 65536), not -1"),
    (["uint8($10000)"], "address must be in range(0, 65536), not 65536"),
    (["uint16($FEFE) = [1, 2]"], "address $FF00 is unassigned"),
    (["uint8($FEFF, 3)"], "address $FF00 is unassigned"),
    (["peek uint8($FFCF)"], "address $FFCF is unassigned"),
    (["uint16(xram($FFFE)) = [1, 2]"], "memory out of range: 4 bytes at $FFFE"),
    (["uint16($1000) = 436", "expect uint16($1000) == 437"],
     "expected uint16($1000) == 437, got 436 == 437"),
    (["uint8($1000) = 0", "expect uint8($1000)"], "expected uint8($1000), got 0"),
    (["uint8($1000) = 7", "expect not uint8($1000) > 5"], "expected not uint8($1000) > 5, got 7 > 5"),
    (["uint8($1000) = 7", "wait uint8($1000) < 3 within 2"],
     "wait uint8($1000) < 3 timed out after 2 frames, got 7 < 3"),
    (["uint8($1000) = [7, 8]", "expect 5 in uint8($1000, 2)"],
     "expected 5 in uint8($1000, 2), got 5 in [7, 8]"),
    # A symbol is read where it is, and a number is in XRAM only by xram().
    (["uint16(tiles) = $1234", "uint16($3000) = 1", "uint8(xram(tiles + 1)) += 1",
      "expect uint16(xram($3000)) == $1334 and uint8(tiles + 1) == $13 and uint8(uint8(tiles)) == uint8($34)",
      "uint16(table) = tiles", "expect uint8(xram(uint16(table))) == $34 and uint8(xram(1) + tiles) == $13",
      "poke uint8(xram($3000) + 1) 5", "expect uint16(tiles) == $0534 and uint16($3000) == 1"], None),
    (["expect uint8(xram(table + 2)) == 1"], "'table' is not in XRAM"),
    (["expect uint8(table + xram(2)) == 1"], "'table' is not in XRAM"),
    (["expect uint8(xram(2) + table) == 1"], "'table' is not in XRAM"),
    (["run to xram($0200)"], "address $0200 is in XRAM"),
    # A type has nothing in front.
    (["expect xram.uint8($1000) == 1"], "invalid syntax: 'xram.uint8'"),
    (["xram.uint16(tiles, 2) = [1, 2]"], "invalid syntax: 'xram.uint16'"),
    (["poke xram.uint8($1000) 1"], "invalid syntax: 'xram.uint8'"),
    (["expect castle.uint8($4000) == 1"], "invalid syntax: 'castle.uint8'"),
    (["expect castle.hall.int16(torch) == 1"], "invalid syntax: 'castle.hall.int16'"),
    # What is in an overlay is there only while that is loaded.
    ([CAVE, "expect uint8(door) == $18"], "overlay 'castle' is not loaded"),
    ([CAVE, "uint8(door + 1) = $18"], "overlay 'castle' is not loaded"),
    ([CASTLE, "expect uint8(bats) == 1"], "overlay 'cave' is not loaded"),
    # catches: an overlay inside one that is not loaded is taken for loaded by its bytes
    ([CAVE, HALL, "expect uint8(castle.torch) == $42"], "overlay 'castle.hall' is not loaded"),
    ([CASTLE, HALL, "expect uint8(castle.torch) == $42"], None),
    # catches: a name of an overlay inside is read while that is not loaded
    ([CASTLE, "uint8($4100) = [0, 0, 0, 0, 0, 0, 0, 0]", "expect uint8(castle.torch) == 1"],
     "overlay 'castle.hall' is not loaded"),
    (["run to tiles"], "'tiles' is in XRAM"),
    (["call $10000"], "address must be in range(0, 65536), not 65536"),
    ([CAVE, "call door"], "overlay 'castle' is not loaded"),
    (["run to $1000 within 2"], "run to $1000 timed out after 2 frames"),
] + [([f"expect {shown(form, text)}"], message) for form, text, message in LOOKUPS]

# The lines of a name alone, and their answers.
NAMES = [
    ("table", {"address": 0x1500, "size": 14, "type": None}),
    ("(table)", {"address": 0x1500, "size": 14, "type": None}),
    ("tiles", {"address": 0x3000, "size": 4, "type": None, "memory": "xram"}),
    ("main", {"address": 0x210, "type": None}),
    ("stdout", {"address": 0x1400, "size": 2, "type": None}),
    ("XRAM_PSG", 0x1200),
    ("dude_t.at.y", 3),
    ("sizeof(table)", 14),
    # A struct with members whose size alone is known, and one that was taken apart.
    ("dude.at", {"address": 0x1801, "type": "struct at_t", "value": {"x": None, "y": None}}),
    ("shot", {"address": 0x1900, "type": "shot_t",
              "value": {"x": -2, "at": [[1, 2, 3], [4, 5, 6]], "up": 1, "kind": -1, "next": 0x1234, "speed": None,
                        "low": 5, "high": -3, "w": 0x0201, "c": [1, 2]}}),
    ("shot.x", {"address": 0x1900, "type": "int16", "value": -2}),
    ("shot.at", {"address": 0x1902, "type": "uint8[2][3]", "value": [[1, 2, 3], [4, 5, 6]]}),
    ("shot.up", {"address": 0x1908, "type": "_Bool", "value": 1}),
    ("shot.kind", {"address": 0x1909, "type": "enum kind", "value": -1}),
    ("shot.next", {"address": 0x190A, "type": "shot_t *", "value": 0x1234}),
    ("shot.speed", {"address": 0x190C, "type": "float", "value": None}),
    ("apart", {"address": None, "type": "struct point_t", "value": {"x": 258, "y": None}}),
    ("apart.x", {"address": 0x1940, "type": "int16", "value": 258}),
    ("open", {"address": 0x1900, "type": "int16[]", "value": None}),
    # A struct of cc65, of which only the size is known.
    ("sealed", {"address": 0x1950, "size": 5, "type": None}),
]
SHOT = ("uint8($1900) = [$FE, $FF, 1, 2, 3, 4, 5, 6, 1, $FF, $34, $12, 0, 0, $80, $3F, $D5, 1, 2]",
        "uint16($1940) = 258")


def test_symbols_fail():
    errors = []
    with rp6502.Emu() as emu:
        for (*before, last), want in CASES:
            for line in before:
                emu(line)
            try:
                emu(last)
                reason = None
            except rp6502.ScriptError as e:
                reason = e.reason
            if reason != want:
                errors.append(f"{last!r} should fail with {want!r}, not {reason!r}")
    assert not errors, "\n".join(errors)


def test_names():
    """A name alone tells all that is known about it."""
    errors = []
    with rp6502.Emu() as emu:
        for line in SHOT:
            emu(line)
        for name, want in NAMES:
            got = emu(name)
            if got != want or type(got) is dict and list(got) != list(want):
                errors.append(f"{name} is {got}, not {want}")
        for line, overlay, door in (CASTLE, "castle", 0x18), (CAVE, "cave", None):
            emu(line)
            got = emu("door"), emu("gate")
            want = ({"address": 0x4008, "size": 1, "type": None, "overlay": "castle"},
                    {"address": 0x4008, "type": "uint8", "value": door, "overlay": "castle"})
            if got != want:
                errors.append(f"door and gate with {overlay} are {got}")
    assert not errors, "\n".join(errors)


def check(sym, found, lookups):
    """The errors of the lookups in sym that do not give what they should."""
    errors = []
    for form, text, want in found:
        got = getattr(sym, form)(text) if form else sym[text]
        if got != want:
            errors.append(f"{shown(form, text)} is {got}, not {want}")
    for form, text, want in lookups:
        try:
            got = getattr(sym, form)(text) if form else sym[text]
            errors.append(f"{shown(form, text)} is {got}, not a KeyError")
        except KeyError as e:
            if e.args[0] != want:
                errors.append(f"{shown(form, text)} raises {e.args[0]!r}, not {want!r}")
    return errors


def test_symbols_python():
    with rp6502.Emu() as emu:
        sym = emu.sym
    errors = check(sym, FOUND, LOOKUPS + PATHS_FAIL)
    # A plain name with one value is in the dict, and only such a name.
    if "table" not in sym or "LEVELS" in sym or "gone" in sym:
        errors.append(f"the dict holds {sorted(sym)}")
    assert not errors, "\n".join(errors)


def test_all():
    test_symbols_fail()
    test_names()
    test_symbols_python()


TESTS = {"symbols_fail": test_all}
TESTS[sys.argv.pop(1)]()
