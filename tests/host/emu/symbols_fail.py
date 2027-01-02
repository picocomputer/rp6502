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
    ("size", "hit", "symbol 'hit' is ambiguous: src/game.c/hit src/sound.c/hit"),
    ("len", "hit", "symbol 'hit' is ambiguous: src/game.c/hit src/sound.c/hit"),
    ("len", "events", "object of type 'int' has no len()"),
    ("", "gone", "'gone' is not in the linked program"),
    ("size", "nope", "symbol 'nope' is not defined"),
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
    ("len", "open", "object of type 'int' has no len()"),
    ("len", "XRAM_PSG", "object of type 'int' has no len()"),
    ("len", "nope", "symbol 'nope' is not defined"),
    ("", "castle.wall.z", "symbol 'castle.wall.z' is not defined"),
]

# Lookups that fail only in Python: of a path, which the emulator does not take, of a
# size that is None there, and of a name that is the machine's in len().
PYTHON_FAILS = [
    ("size", "XRAM_PSG", "'XRAM_PSG' has no size"),
    ("size", "main", "'main' has no size"),
    ("len", "src/game.c/hit", "object of type 'int' has no len()"),
    ("len", "stdout", "object of type 'int' has no len()"),
    ("size", "src/shop.c/nope", "symbol 'src/shop.c/nope' is not defined"),
    ("", "src/other.c/LEVELS", "symbol 'src/other.c/LEVELS' is not defined"),
]

# Lookups that work, as (form, text, value).
FOUND = [
    ("size", "table", 14), ("len", "table", 7),
    ("size", "src/sound.c/hit", 8), ("len", "src/sound.c/hit", 8),
    ("size", "src/game.c/hit", 1), ("", "src/shop.c/LEVELS", 3),
    ("", "src/upgrades.c/LEVELS", 5), ("size", "events", 1),
    ("", "src/game.c/events", 0x1700), ("", "src/main.c/events", 0x1701),
    ("", "table", 0x1500), ("size", "both", 4), ("size", "gone", 6), ("len", "gone", 3),
    ("size", "src/main.c/table", 14), ("", "src/any.c/XRAM_PSG", 0x1200),
    ("", "src/x.c/stdout", 0x1400), ("", "stdout", 0x1400),
    ("", "NEG", -20),
    ("", "dude.lives", 0x1800), ("", "dude.at.y", 0x1803), ("size", "dude.at", 4),
    ("", "dude_t.at.y", 3), ("", "at_t.y", 2), ("size", "dude", 5), ("size", "dude_t", 5),
    ("size", "dude_t.at", 4), ("", "dudes.at", 0x1811), ("size", "dudes", 15),
    ("len", "dudes", 3), ("", "src/game.c/dude.at.x", 0x1801),
    ("", "player.y", 0x1822), ("", "blip", 0x1840), ("", "hero.y", 0x1860),
    ("", "foe.l", 0x1875), ("", "row", 0x1880), ("", "bits.g", 0x18D2),
    ("", "bits.w", 0x18D4), ("", "bits_t.c", 4),
    ("len", "deep", 2), ("size", "deep", 96), ("len", "none", 0), ("size", "none", 0),
    # catches: a name inside an overlay that ends at the name of that.
    ("", "castle.wall.y", 0x4011), ("len", "castle.wall", 3), ("size", "castle.wall", 6),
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
    (["keyboard.NOPE = 1"], "'keyboard' has no attribute 'NOPE'"),
    (["input NOPE"], "unknown key 'NOPE'"),
    # A character in single quotes is a number, and a # in it begins no comment.
    (["uint8($1000) = ['h', ' ', ')', '#', '\\''] # these", "expect uint8($1000, 5) == [104, 32, 41, 35, 39]",
      "expect uint8($1003) == '#' # this", "wait uint8($1002) == ')' within 1", "expect 'text'"],
     "expected a character, but string of length 4 found"),
    (["expect nope == '('"], "symbol 'nope' is not defined"),
    # catches: a name of the program that is taken for the machine's, and the other way.
    (["expect addr(stdout) == $1400 and stdout != $1400 and uint8(stdout) == uint8($1400)", "stdout = 5"],
     "expected a string, not 'int'"),
    (["mouse.left = 1", "expect mouse.left and uint8(tiles + mouse.right) == uint8(tiles)", "expect addr(mouse)"],
     "symbol 'mouse' is not defined"),
    (["run to stdout within 1"], "run to stdout timed out after 1 frame"),
    (["run to mouse"], "expected an integer, not 'dict'"),
    (["call stdout.x"], "symbol 'stdout.x' is not defined"),
    (["expect .mouse"], "invalid syntax: '.'"),
    (["poke mouse 1"], "expected memory, not 'mouse'"),
    (["poke table[1 + 1] 1"], "expected memory, not 'table[1 + 1]'"),
    (["expect screenshot"], "symbol 'screenshot' is not defined"),
    (["expect pad[0]"], "symbol 'pad[0]' is not defined"),
    # A / divides.
    (["expect src/game.c/events"], "expected an integer, not 'float'"),
    (["expect size(src/game.c/events)"], "invalid syntax: '/'"),
    (["expect address(table)"], "invalid syntax: '('"),
    (["expect sizeof(table)"], "invalid syntax: '('"),
    # An index is one of an array.
    (["expect table[7] == 1"], "list index out of range"),
    (["expect dudes[2].at.x == dudes + 11 and dudes[3].at.x"], "list index out of range"),
    (["expect shot.at[1][2] == $1907 and len(shot.at) == 2 and len(shot.at[1]) == 3 and shot.at[1][3]"],
     "list index out of range"),
    (["shot.at[1][2][0]"], "'shot.at[1][2]' is not an array"),
    (["table[2 ** 40]"], "list index out of range"),
    (["expect dude[0] == 1"], "'dude' is not an array"),
    (["expect main[0] == 1"], "'main' is not an array"),
    (["expect XRAM_PSG[0] == 1"], "'XRAM_PSG' is not an array"),
    (["expect nope[0] == 1"], "symbol 'nope[0]' is not defined"),
    (["val(open) = [1]"], "'open' has no count"),
    (["val(none) = []", "expect val(none) == []", "none[0]"], "list index out of range"),
    (["val(deep[1][0][1]) = [[1, 2, 3], [4, 5, 6]]", "expect val(deep[1][0][1][1]) == [4, 5, 6] and len(deep[1][0][1]) == 2",
      "expect addr(deep[1][1][1][1][2]) == addr(deep) + 94", "deep[1][0][1][1][3]"],
     "list index out of range"),
    ([CASTLE, "expect wall[1].y == castle.wall[1].y == $4013 and val(wall[2].x) == $24 and wall.y == $4011",
      "val(castle.wall[1].y) = 9", "expect uint8(wall[1]) == $22 and uint8($4013) == 9", "wall[3]"],
     "list index out of range"),
    ([CAVE, "expect addr(wall[1].x) == $4012", "val(wall[1].x)"], "overlay 'castle' is not loaded"),
    (["expect open[3] == $1906 and open[$8000]"], "list index out of range"),
    (["uint16(table) = [1, 2, 3]", "expect uint16(table, 3)[1] == 2 and uint16(table[1]) == 2 and (table)[1] == table + 2",
      "expect hits[3] == $18B6 and dude_t.at.y == 3", "expect hero.y[0]"], "'hero.y' is not an array"),
    (["expect len(dude)"], "object of type 'int' has no len()"),
    # len() of a value, and of a name in parentheses.
    (["uint8($1000) = [1, 2, 3]", "expect len(uint8($1000, 3)) == 3 and len(val(shot.at)) == 2 and len(val(shot.c)) == len(shot.c) == 2",
      "expect len(val(shot.at)[1]) == 3 and len((shot.at)[1]) == 3 and len((dudes)) == 3 and len([1, \"a\"]) == 2 and len(\"caf\u00e9\") == 4",
      "len(val(shot.x))"], "object of type 'int' has no len()"),
    (["len(table + 1)"], "object of type 'int' has no len()"),
    (["len(val(shot))"], "object of type 'dict' has no len()"),
    (["len(val(open))"], "object of type 'NoneType' has no len()"),
    (["count(table)"], "invalid syntax: '('"),
    # A negative index counts from the end.
    (["expect table[-1] == table[6] and table[-7] == table and uint16(table[-1]) == uint16(table + 12)",
      "expect dudes[-1].at.x == dudes + 11 and shot.at[-1][-3] == shot.at[1] and hits[-1] == $18B6 and size(dudes[-1]) == 5",
      "table[-8]"], "list index out of range"),
    (["val(shot.at[-1][-1]) = 9", "expect val(shot.at[1][2]) == 9 == val(shot.at)[-1][-1]", "table[-2 ** 63]"],
     "list index out of range"),
    (["open[-1]"], "list index out of range"),
    (["table[2 ** 63]"], "list index out of range"),
    (["none[-1]"], "list index out of range"),
    # None, and a number in hex.
    (["expect type(table) is None and type(shot.x) is not None and not (type(shot.x) is None)", "expect status.exit is not None"],
     "expected status.exit is not None, got None is not None"),
    (["expect table is 5"], "invalid syntax: '5'"),
    (["expect hex(table) == \"0x1500\" and hex(-5) == \"-0x5\" and hex(NEG) == \"-0x14\"", "hex(\"5\")"],
     "expected an integer, not 'str'"),
    # What a name has not is None, and val() needs a type.
    (["expect [addr(XRAM_PSG), size(XRAM_PSG), type(XRAM_PSG), overlay(XRAM_PSG), val(XRAM_PSG)] == [None, None, None, None, $1200]",
      "expect [size(main), type(main), overlay(main), type(table), addr(apart), addr(main)] == [None, None, None, None, None, $210]",
      "expect overlay(door) == \"castle\" and type(shot.x) == \"int16\" and type(dude) == \"dude_t\" and size(dudes) == 15",
      "expect val(table)"], "'table' has no type"),
    (["expect val(main)"], "'main' has no type"),
    (["val(table) = 1"], "'table' has no type"),
    (["val(XRAM_PSG) = 1"], "cannot assign to 'val(XRAM_PSG)'"),
    # val() by the type of C.
    (["val(shot.x) = -300", "val(shot.x) -= 1", "expect val(shot.x) == -301 == int16(shot.x)", "val(shot.x) = 32768"],
     "int16 must be in range(-32768, 32768), not 32768"),
    (["val(shot.up) = True", "expect val(shot.up) == 1", "val(shot.up) = 2"], "_Bool must be in range(0, 2), not 2"),
    (["val(shot.kind) = -1", "expect val(shot.kind) == -1", "val(shot.kind) = 200", "expect val(shot.kind) == 200",
      "val(shot.kind) = -2"], "kind must be in range(0, 256), not -2"),
    (["val(shot.next) = $1234", "expect val(shot.next) == $1234 and type(shot.next) == \"shot_t *\"", "val(shot.next) = -1"],
     "shot_t * must be in range(0, 65536), not -1"),
    # catches: a bit field that changes its neighbor
    (["uint8($1910) = $A5", "val(shot.low) = 7", "expect uint8($1910) == $A7", "val(shot.high) = -8",
      "expect uint8($1910) == $87 and val(shot.high) == -8", "val(shot.low) = 16"], "uint8 must be in range(0, 16), not 16"),
    (["expect val(shot.speed) == None", "val(shot.speed) = 1"], "cannot assign to 'val(shot.speed)'"),
    (["val(shot.at) = [[3, 2, 1], [0, 5, 6]]", "val(shot.at) = [[1, 2, 3], [4]]", "expect val(shot.at) == [[1, 2, 3], [4, 5, 6]]", "val(shot.at[1]) = [7, 8]", "expect val(shot.at) == [[1, 2, 3], [7, 8, 6]]",
      "val(shot.at) = [[1], [2, 3, 4, 5]]"], "expected at most 3 elements, got 4"),
    # catches: a list that is written in part
    (["val(shot.at) = [[1, 2], [4, 256]]"], "uint8 must be in range(0, 256), not 256"),
    (["expect val(shot.at[0]) == [1, 2, 3]", "val(shot.at) = [1]"], "expected a list of 3, not 'int'"),
    (["val(shot.at[1][2]) += 1", "expect val(shot.at[1]) == [7, 8, 7]", "val(shot) = 1"],
     "cannot assign to a whole struct: 'shot'"),
    (["val(apart.x) = 259", "expect val(apart) == val(apart) and val(apart).x == 259 and val(apart.y) == None", "val(apart.y) = 1"],
     "'apart.y' is not in memory as it is declared"),
    (["expect val(shot).nope"], "'shot_t' has no attribute 'nope'"),
    (["expect size(table"], "'(' was never closed"),
    (["expect 1 + size( )"], "invalid syntax: ')'"),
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
    ([CAVE, "expect addr(gate) == $4008 and size(gate) == 1 and type(gate) == \"uint8\" and overlay(gate) == \"castle\"",
      "expect val(gate) == 1"], "overlay 'castle' is not loaded"),
    ([CAVE, "val(gate) = 1"], "overlay 'castle' is not loaded"),
    ([CASTLE, "expect val(gate) == $18", "val(gate) ^= 1", "expect uint8(addr(gate)) == $19", CAVE, "expect uint8(addr(gate))"],
     "overlay 'castle' is not loaded"),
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


def entry(addr, size=None, type=None, val=None, overlay=None, **memory):
    return {"addr": addr, "size": size, "type": type, "val": val, "overlay": overlay, **memory}


# The lines of a name alone, and their answers.
NAMES = [
    ("table", entry(0x1500, 14)),
    ("(table)", entry(0x1500, 14)),
    ("tiles", entry(0x3000, 4, memory="xram")),
    ("main", entry(0x210)),
    ("XRAM_PSG", 0x1200),
    ("dude_t.at.y", 3),
    ("size(table)", 14),
    ("table[3]", entry(0x1506, 2)),
    ("table[-1]", entry(0x150C, 2)),
    ("hex(table[3])", "0x1506"),
    # A struct with members whose size alone is known, and one that was taken apart.
    ("dude.at", entry(0x1801, 4, "at_t", {"x": None, "y": None})),
    ("dudes[1]", entry(0x1815, 5, "dude_t", {"lives": None, "at": {"x": None, "y": None}})),
    ("dudes[1].at.y", entry(0x1818, 2)),
    ("shot", entry(0x1900, 19, "shot_t",
                   {"x": -2, "at": [[1, 2, 3], [4, 5, 6]], "up": 1, "kind": -1, "next": 0x1234, "speed": None,
                    "low": 5, "high": -3, "w": 0x0201, "c": [1, 2]})),
    ("shot.x", entry(0x1900, 2, "int16", -2)),
    ("shot.at", entry(0x1902, 6, "uint8[2][3]", [[1, 2, 3], [4, 5, 6]])),
    ("shot.at[1]", entry(0x1905, 3, "uint8[3]", [4, 5, 6])),
    ("( shot.at [ 2 - 1 ] ) [ uint8($1902) ]", entry(0x1906, 1, "uint8", 5)),
    ("shot.up", entry(0x1908, 1, "_Bool", 1)),
    ("shot.kind", entry(0x1909, 1, "kind", -1)),
    ("shot.next", entry(0x190A, 2, "shot_t *", 0x1234)),
    ("shot.speed", entry(0x190C, 4, "float")),
    ("apart", entry(None, 4, "point_t", {"x": 258, "y": None})),
    ("apart.x", entry(0x1940, 2, "int16", 258)),
    ("open", entry(0x1900, None, "int16[]")),
    ("none", entry(0x1900, 0, "int16[0]", [])),
    ("deep[1][1]", entry(0x1948, 24, "int16[2][2][3]", [[[0] * 3] * 2] * 2)),
    ("open[1]", entry(0x1902, 2, "int16", 0x0201)),
    # A struct of cc65, of which only the size is known.
    ("sealed", entry(0x1950, 5)),
]
SHOT = ("uint8($1900) = [$FE, $FF, 1, 2, 3, 4, 5, 6, 1, $FF, $34, $12, 0, 0, $80, $3F, $D5, 1, 2]",
        "uint16($1940) = 258", f"uint8($1948) = {[0] * 24}")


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
            want = entry(0x4008, 1, None, None, "castle"), entry(0x4008, 1, "uint8", door, "castle")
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
    errors = check(sym, FOUND, LOOKUPS + PYTHON_FAILS)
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
