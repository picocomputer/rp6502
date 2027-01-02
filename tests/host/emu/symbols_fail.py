#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Each way a name or a number in memory can fail has its own message, and the
emulator goes on after it. The lookups in Python's rp6502.Symbols give the same
values and messages as the emulator's."""

import subprocess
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
    ("len", "hit", "symbol 'hit' is ambiguous: src/game.c/hit src/sound.c/hit"),
    ("", "gone", "'gone' is not in the linked program"),
    ("sizeof", "nope", "symbol 'nope' is not defined"),
    ("", "both", "symbol 'both' is ambiguous: src/game.c/both"),
    ("", "L0010", "symbol 'L0010' is ambiguous"),
    ("", "XRAM_PSGG", "symbol 'XRAM_PSGG' is not defined"),
    ("", "dude.name", "symbol 'dude.name' is not defined"),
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
    ("len", "stdout", "object of type 'int' has no len()"),
    ("len", "XRAM_PSG", "object of type 'int' has no len()"),
    ("len", "nope", "symbol 'nope' is not defined"),
    ("", "castle.wall.z", "symbol 'castle.wall.z' is not defined"),
]

# Lookups that fail only in Python: of a path, which the emulator does not take, of a
# number, of a class, and of names that are not one.
PYTHON_FAILS = [
    ("sizeof", "XRAM_PSG", "'XRAM_PSG' has no size"),
    ("", "dude_t", "symbol 'dude_t' is not defined"),
    ("len", "events", "object of type 'int' has no len()"),
    ("len", "src/game.c/hit", "object of type 'int' has no len()"),
    ("sizeof", "src/shop.c/nope", "symbol 'src/shop.c/nope' is not defined"),
    ("", "src/other.c/LEVELS", "symbol 'src/other.c/LEVELS' is not defined"),
]

# Lookups that work, as (form, text, value).
FOUND = [
    ("sizeof", "table", 14), ("len", "table", 7),
    ("sizeof", "src/sound.c/hit", 8), ("len", "src/sound.c/hit", 8),
    ("sizeof", "src/game.c/hit", 1), ("", "src/shop.c/LEVELS", 3),
    ("", "src/upgrades.c/LEVELS", 5), ("sizeof", "events", 1),
    ("", "src/game.c/events", 0x1700), ("", "src/main.c/events", 0x1701),
    ("", "table", 0x1500), ("sizeof", "both", 4), ("sizeof", "gone", 6), ("len", "gone", 3),
    ("sizeof", "src/main.c/table", 14), ("", "src/any.c/XRAM_PSG", 0x1200),
    ("", "src/x.c/stdout", 0x1400), ("", "stdout", 0x1400),
    ("", "NEG", -20),
    ("", "dude.lives", 0x1800), ("", "dude.at.y", 0x1803), ("sizeof", "dude.at", 4),
    ("", "dude_t.at.y", 3), ("", "at_t.y", 2), ("sizeof", "dude", 5), ("sizeof", "dude_t", 5),
    ("sizeof", "dude_t.at", 4), ("", "dudes.at", 0x1811), ("sizeof", "dudes", 15),
    ("len", "dudes", 3), ("", "src/game.c/dude.at.x", 0x1801),
    ("", "player.y", 0x1822), ("", "blip", 0x1840), ("", "hero.y", 0x1860),
    ("", "foe.l", 0x1875), ("", "row", 0x1880), ("", "bits.g", 0x18D2),
    ("", "bits.w", 0x18D4), ("", "bits_t.c", 4),
    ("len", "deep", 2), ("sizeof", "deep", 96), ("len", "none", 0), ("sizeof", "none", 0),
    # catches: a name inside an overlay that ends at the name of that.
    ("", "castle.wall.y", 0x4011), ("len", "castle.wall", 3), ("sizeof", "castle.wall", 6),
]


def shown(form, text):
    """The lookup as a script writes it."""
    return f"{form}({text})" if form else f"({text})"


CASTLE = f"val($4000, uint8 * 32) = {[0x10 + i for i in range(32)]}"
CAVE = f"val($4000, uint8 * 32) = {[0x80 + i for i in range(32)]}"
HALL = f"val($4100, uint8 * 8) = {[0x40 + i for i in range(8)]}"

# The lines to send, and the message the last one fails with.
CASES = [
    (["val(XRAM+XRAM_PSGG, uint8) = $00"], "symbol 'XRAM_PSGG' is not defined"),
    (["expect XRAM_PSG // 0"], "division by zero"),
    (["expect XRAM_PSG +"], "expected a value after '+'"),
    (["keyboard.NOPE = 1"], "'keyboard' has no attribute 'NOPE'"),
    (["input NOPE"], "unknown key 'NOPE'"),
    # A character in single quotes is a number, and a # in it begins no comment.
    (["val($1000, uint8 * 5) = ['h', ' ', ')', '#', '\\''] # these", "expect val($1000, uint8 * 5) == [104, 32, 41, 35, 39]",
      "expect val($1003, uint8) == '#' # this", "wait val($1002, uint8) == ')' within 1", "expect 'text'"],
     "expected a character, but string of length 4 found"),
    (["expect nope == '('"], "symbol 'nope' is not defined"),
    # catches: a name of the program that is taken for the machine's, and the other way.
    (["expect stdout != $1400 and val(stdout, uint8) == val($1400, uint8) and sizeof(stdout) == 2", "stdout = 5"],
     "expected a string, not 'int'"),
    (["mouse.left = 1", "expect mouse.left and val(tiles + mouse.right, uint8) == val(tiles, uint8)", "expect sizeof(mouse)"],
     "object of type 'dict' has no sizeof()"),
    (["run to stdout within 1"], "run to stdout timed out after 1 frame"),
    (["run to mouse"], "expected an integer, not 'dict'"),
    (["call stdout.x"], "symbol 'stdout.x' is not defined"),
    (["expect .mouse"], "invalid syntax: '.'"),
    (["poke mouse 1"], "expected an integer, not 'dict'"),
    (["expect screenshot"], "symbol 'screenshot' is not defined"),
    (["expect pad[0]"], "symbol 'pad' is not defined"),
    # A / divides.
    (["expect src/game.c/events"], "expected an integer, not 'float'"),
    (["expect sizeof(src/game.c/events)"], "expected an integer, not 'float'"),
    # An index is one of an array.
    (["expect table[7] == 1"], "list index out of range"),
    (["expect dudes[2].at.x == dudes + 11 and dudes[3].at.x"], "list index out of range"),
    (["expect shot.at[1][2] == $1907 and len(shot.at) == 2 and len(shot.at[1]) == 3 and shot.at[1][3]"],
     "list index out of range"),
    (["shot.at[1][2][0]"], "'shot.at[1][2]' is not an array"),
    (["table[2 ** 40]"], "list index out of range"),
    (["expect dude[0] == 1"], "'dude' is not an array"),
    (["expect blip[0] == 1"], "'int' object is not subscriptable"),
    (["expect nope[0] == 1"], "symbol 'nope' is not defined"),
    (["val(open) = [1]"], "'int16[]' has no count"),
    (["val(none) = []", "expect val(none) == []", "none[0]"], "list index out of range"),
    (["val(deep[1][0][1]) = [[1, 2, 3], [4, 5, 6]]", "expect val(deep[1][0][1][1]) == [4, 5, 6] and len(deep[1][0][1]) == 2",
      "expect deep[1][1][1][1][2] == deep + 94", "deep[1][0][1][1][3]"],
     "list index out of range"),
    ([CASTLE, "expect wall[1].y == castle.wall[1].y == $4013 and val(wall[2].x) == $24 and wall.y == $4011",
      "val(castle.wall[1].y) = 9", "expect val(wall[1].x) == $22 and val($4013, uint8) == 9", "wall[3]"],
     "list index out of range"),
    ([CAVE, "expect wall[1].x == $4012", "val(wall[1].x)"], "overlay 'castle' is not loaded"),
    (["expect open[3] == $1906 and open[$8000]"], "list index out of range"),
    (["val(table, uint16 * 3) = [1, 2, 3]", "expect val(table[1], uint16) == 2 and (table)[1] == table + 2",
      "expect hits[3] == $18B6 and dude_t.at.y == 3", "expect hero.y[0]"], "'hero.y' is not an array"),
    (["expect len(dude)"], "object of type 'int' has no len()"),
    (["val($1000, uint8 * 3) = [1, 2, 3]", "expect len(val($1000, uint8 * 3)) == 3 and len(val(shot.at)) == 2 and len(val(shot.c)) == len(shot.c) == 2",
      "expect len(val(shot.at)[1]) == 3 and len((shot.at)[1]) == 3 and len((dudes)) == 3 and len([1, \"a\"]) == 2 and len(\"caf\u00e9\") == 4",
      "len(val(shot.x))"], "object of type 'int' has no len()"),
    # A negative index counts from the end.
    (["expect table[-1] == table[6] and table[-7] == table and sizeof(dudes[-1]) == 5",
      "expect dudes[-1].at.x == dudes + 11 and shot.at[-1][-3] == shot.at[1] and hits[-1] == $18B6",
      "table[-8]"], "list index out of range"),
    (["val(shot.at[-1][-1]) = 9", "expect val(shot.at[1][2]) == 9 == val(shot.at)[-1][-1]", "table[-2 ** 63]"],
     "list index out of range"),
    (["open[-1]"], "list index out of range"),
    (["none[-1]"], "list index out of range"),
    # None, and a number in hex.
    (["expect status.exit is not None"], "expected status.exit is not None, got None is not None"),
    (["expect hex(table) == \"0x1500\" and hex(-5) == \"-0x5\" and hex(NEG) == \"-0x14\"", "hex(\"5\")"],
     "expected an integer, not 'str'"),
    # val() needs a class.
    (["expect val(table)"], "'table' has no type: val(table, uint8)"),
    (["val(table) = 1"], "'table' has no type: val(table, uint8)"),
    (["expect val(blip)"], "'blip' has no type: val(blip, uint8)"),
    (["val(XRAM_PSG) = 1"], "'XRAM_PSG' has no type: val(XRAM_PSG, uint8)"),
    (["val(sealed)"], "'sealed' has no type: val(sealed, uint8)"),
    (["val(shot.x + 1)"], "'shot.x + 1' has no type: val(shot.x + 1, uint8)"),
    # The types of C.
    (["val(shot.x) = -300", "val(shot.x) -= 1", "expect val(shot.x) == -301 == val(shot.x, int16)", "val(shot.x) = 32768"],
     "int16 must be in range(-32768, 32768), not 32768"),
    (["val(shot.up) = True", "expect val(shot.up) == 1", "val(shot.up) = 2"], "_Bool must be in range(0, 2), not 2"),
    (["val(shot.kind) = -1", "expect val(shot.kind) == -1", "val(shot.kind) = 200", "expect val(shot.kind) == 200",
      "val(shot.kind) = -2"], "kind must be in range(0, 256), not -2"),
    (["val(shot.next) = $1234", "expect val(shot.next) == $1234", "val(shot.next) = -1"],
     "shot_t * must be in range(0, 65536), not -1"),
    # catches: a bit field that changes its neighbor
    (["val($1910, uint8) = $A5", "val(shot.low) = 7", "expect val($1910, uint8) == $A7", "val(shot.high) = -8",
      "expect val($1910, uint8) == $87 and val(shot.high) == -8", "val(shot.low) = 16"], "uint8 must be in range(0, 16), not 16"),
    (["val(shot.speed) = 1"], "cannot assign to 'float'"),
    # catches: a value that cannot be read given as None
    (["val(shot.speed)"], "cannot read 'float'"),
    (["val(open)"], "'int16[]' has no count"),
    (["val(apart.y)"], "'apart.y' is not in memory as it is declared"),
    (["val(shot.at) = [[3, 2, 1], [0, 5, 6]]", "val(shot.at[1]) = [7, 8, 6]", "expect val(shot.at) == [[3, 2, 1], [7, 8, 6]]",
      "val(shot.at) = [[1, 2, 3], [2, 3, 4, 5]]"], "expected a list of 3, got 4"),
    # catches: a list or a tuple that is written in part
    (["val(shot.at) = [[1, 2, 3], [4, 5, 256]]"], "uint8 must be in range(0, 256), not 256"),
    (["expect val(shot.at[0]) == [3, 2, 1]", "val(shot.at) = [[1, 2, 3]]"], "expected a list of 2, got 1"),
    (["val(shot.at) = [1, 2]"], "expected a list of 3, not 'int'"),
    (["val(shot.at[1][2]) += 1", "expect val(shot.at[1]) == [7, 8, 7]", "val(shot) = 1"],
     "expected a tuple for 'shot_t', not 'int'"),
    (["val(apart.x) = 259", "expect val(apart) == (259, None) and val(apart).x == 259 and val(apart).y is None", "val(apart.y) = 1"],
     "'apart.y' is not in memory as it is declared"),
    (["val(apart) = (1, 2)"], "'apart' is not in memory as it is declared"),
    (["expect val(apart.x) == 259", "expect val(shot).nope"], "'shot_t' has no field 'nope'"),
    (["val(gone)"], "'gone' is not in the linked program"),
    # A structure is a tuple, and a union all its parts.
    (["val(apart.x, point_t) = (5, -6)", "expect val(apart.x, point_t) == (5, -6) == point_t(5, -6) != point_t(5, 6)",
      "expect val(apart.x, point_t).y == -6 == val(apart.x, point_t)[1] and val(apart.x, point_t * 2)[0] == (5, -6)",
      "val(apart.x, point_t) = (7, 40000)"], "int16 must be in range(-32768, 32768), not 40000"),
    (["expect val(apart.x, point_t) == (5, -6)", "val(apart.x, point_t) = (7,)"], "'point_t' has 2 fields, not 1"),
    (["val(apart.x, point_t) = [7, 8]"], "expected a tuple for 'point_t', not 'list'"),
    (["val($1000, word_or_bytes) = (258,)", "expect val($1000, word_or_bytes) == (258, [2, 1]) == word_or_bytes(258)",
      "val($1000, word_or_bytes) = val($1000, word_or_bytes)", "expect word_or_bytes(258).c[1] == 1 and word_or_bytes.c[1] == 1",
      "word_or_bytes(1, 2, 3)"], "'word_or_bytes' has 2 fields, not 3"),
    (["expect point_t([(1, 2), (3, 4)]) == [(1, 2), (3, 4)] and sizeof(point_t * 3) == 12 and sizeof(point_t(1, 2)) == 4 and point_t.y == 2",
      "point_t(1)"], "'point_t' has 2 fields, not 1"),
    (["point_t(1, 2).z"], "'point_t' has no field 'z'"),
    (["expect crc(point_t(1, 2)) == crc(uint16([1, 2])) == crc([1, 0, 2, 0])", "expect val(shot).at[1][0] == 7 and val(shot)[0] == -301", "point_t"], None),
    (["expect sizeof(table"], "'(' was never closed"),
    (["expect 1 + sizeof( )"], "sizeof() takes exactly one argument (0 given)"),
    (["expect sizeof(blip)"], "object of type 'int' has no sizeof()"),
    # A name of a command, an address and a value.
    (["poke $1000 1", "expect val($1000, uint8) == 1", "poke $1000"], "missing required argument"),
    (["poke $1000 1 2"], "invalid syntax: '2'"),
    (["table = 1"], "cannot assign to 'table'"),
    (["val($1000, uint8) = 5", "poke $1000 256"], "uint8 must be in range(0, 256), not 256"),
    (["poke shot.x -5", "expect val(shot.x) == -5 and val(shot.at) == [[3, 2, 1], [7, 8, 7]]", "poke shot.x 32768"],
     "int16 must be in range(-32768, 32768), not 32768"),
    # catches: a list that poke writes as bytes, or only when it is as long as the array.
    (["poke none [1, -2]", "expect val($1900, int16 * 2) == [1, -2]", "poke shot.x [3, 4]", "expect val($1900, int16 * 2) == [3, 4]",
      "poke shot.at [1]"], "expected a list of 3, not 'int'"),
    (["poke shot.at [[1, 2, 3]]", "expect val(shot.at) == [[1, 2, 3], [7, 8, 7]]", "poke none 1"], "expected a list of 0, not 'int'"),
    (["val($1000, uint8) = -1"], "uint8 must be in range(0, 256), not -1"),
    (["val($1000, int8) = 128"], "int8 must be in range(-128, 128), not 128"),
    (["val($1000, int8 * 2) = [127, -128]", "expect val($1000, int8 * 2) == [127, -128]", "val($1000, int8) = -129"],
     "int8 must be in range(-128, 128), not -129"),
    (["val($1000, uint24) = $1000000"], "uint24 must be in range(0, 16777216), not 16777216"),
    (["val($1000, uint64) = -1"], "uint64 must be in range(0, 18446744073709551616), not -1"),
    (["val($1000, int64 * 2) = [2 ** 63 - 1, -2 ** 63]", "val($1000, int64) = 2 ** 63"],
     "int64 must be in range(-9223372036854775808, 9223372036854775808), not 9223372036854775808"),
    (["val($1000, uint8) = None"], "expected an integer, not 'NoneType'"),
    (["val($1000, uint8 * 2) = [1, [2]]"], "expected an integer, not 'list'"),
    (["val($1000, uint8 * 3) = 1"], "expected a list of 3, not 'int'"),
    (["val($1000, uint8 * 3) = [1, 2]"], "expected a list of 3, got 2"),
    (["val($1000, uint16 * 2) = [1, 2]", "val($1000, uint16 * 1) = [3]", "val($1000, uint16 * 0) = []",
      "expect val($1000, uint16 * 2) == [3, 2] and val($1000, uint16 * 0) == [] and val($1000, uint16 * 1) == [3]",
      "val($1000, uint16 * 2) = [4, 65536]"], "uint16 must be in range(0, 65536), not 65536"),
    (["val($1000, uint16 * 2) = [3, 2]", "poke $1000 [4, 5, -1]"], "uint8 must be in range(0, 256), not -1"),
    (["expect val($1000, uint16 * 2) == [3, 2]"], None),
    (["val($FFFF, uint16) = 1"], "memory out of range: 2 bytes at $FFFF"),
    (["val(-1, uint16) = 1"], "address must be in range(0, 65536), not -1"),
    (["val($10000, uint8)"], "address must be in range(0, 65536), not 65536"),
    (["val(table - $1501, uint8)"], "address must be in range(0, 65536), not -1"),
    (["val($FEFE, uint16 * 2) = [1, 2]"], "address $FF00 is unassigned"),
    (["val($FEFF, uint8 * 3)"], "address $FF00 is unassigned"),
    (["peek $FFCF"], "address $FFCF is unassigned"),
    (["val(XRAM+$FFFE, uint16 * 2) = [1, 2]"], "memory out of range: 4 bytes at $FFFE"),
    (["val($1000, uint16) = 436", "expect val($1000, uint16) == 437"],
     "expected val($1000, uint16) == 437, got 436 == 437"),
    (["val($1000, uint8) = 0", "expect val($1000, uint8)"], "expected val($1000, uint8), got 0"),
    (["val($1000, uint8) = 7", "expect not val($1000, uint8) > 5"], "expected not val($1000, uint8) > 5, got 7 > 5"),
    (["val($1000, uint8) = 7", "wait val($1000, uint8) < 3 within 2"],
     "wait val($1000, uint8) < 3 timed out after 2 frames, got 7 < 3"),
    (["val($1000, uint8 * 2) = [7, 8]", "expect 5 in val($1000, uint8 * 2)"],
     "expected 5 in val($1000, uint8 * 2), got 5 in [7, 8]"),
    # A symbol is read where it is, and a number is in RAM.
    (["val(tiles, uint16) = $1234", "val($3000, uint16) = 1", "val(tiles + 1, uint8) += 1",
      "expect val(XRAM+$3000, uint16) == $1334 and val(tiles + 1, uint8) == $13 and val(tiles - 0, uint8) == $34 and val(RAM+$3000, uint16) == 1",
      "expect val(XRAM + (tiles - XRAM), uint16) == $1334 and tiles - XRAM == $3000",
      "poke XRAM+$3001 5", "expect val(tiles, uint16) == $0534 and val($3000, uint16) == 1"], None),
    (["expect sizeof(RAM) == sizeof(XRAM) == 65536 and RAM == XRAM == 0", "val(table + XRAM, uint8)"], "cannot add two addresses"),
    (["table - tiles"], "cannot subtract addresses in different memories"),
    (["run to XRAM+$0200"], "address $0200 is in XRAM"),
    # What is in an overlay is there only while that is loaded.
    ([CAVE, "expect val(door, uint8) == $18"], "overlay 'castle' is not loaded"),
    ([CAVE, "val(door + 1, uint8) = $18"], "overlay 'castle' is not loaded"),
    ([CAVE, "expect gate == $4008 and sizeof(gate) == 1 and sizeof(gate) == 1", "expect val(gate) == 1"], "overlay 'castle' is not loaded"),
    ([CAVE, "val(gate) = 1"], "overlay 'castle' is not loaded"),
    ([CASTLE, "expect val(gate) == $18", "val(gate) ^= 1", "expect val(gate) == $19", CAVE, "expect val(gate)"],
     "overlay 'castle' is not loaded"),
    ([CASTLE, "expect val(bats, uint8) == 1"], "overlay 'cave' is not loaded"),
    # catches: an overlay inside one that is not loaded is taken for loaded by its bytes
    ([CAVE, HALL, "expect val(castle.torch, uint8) == $42"], "overlay 'castle.hall' is not loaded"),
    ([CASTLE, HALL, "expect val(castle.torch, uint8) == $42"], None),
    # catches: a name of an overlay inside is read while that is not loaded
    ([CASTLE, "val($4100, uint8 * 8) = [0, 0, 0, 0, 0, 0, 0, 0]", "expect val(castle.torch, uint8) == 1"],
     "overlay 'castle.hall' is not loaded"),
    (["run to tiles"], "'tiles' is in XRAM"),
    (["call $10000"], "address must be in range(0, 65536), not 65536"),
    ([CAVE, "call door"], "overlay 'castle' is not loaded"),
    (["run to $1000 within 2"], "run to $1000 timed out after 2 frames"),
    # catches: the address and the value of a command that are read as one expression.
    (["val($1000, int16) = 0", "poke $1000 -1"], "uint8 must be in range(0, 256), not -1"),
] + [([f"expect {shown(form, text)}"], message) for form, text, message in LOOKUPS]


# What a file shows of a symbol alone, and what the pipe has for it: its address.
NAMES = [
    ("table", 'Symbol(name="table", address=0x1500, size=14)', 0x1500),
    ("(table)", 'Symbol(name="table", address=0x1500, size=14)', 0x1500),
    ("tiles", 'Symbol(name="tiles", address=XRAM+0x3000, size=4)', 0x3000),
    ("main", "528", 0x210),
    ("XRAM_PSG", "4608", 0x1200),
    ("dude_t.at.y", "3", 3),
    ("sizeof(table)", "14", 14),
    ("table[-1]", 'Symbol(name="table[-1]", address=0x150C, size=2)', 0x150C),
    ("table + 1", "5377", 0x1501),
    ("hex(table[3])", '"0x1506"', "0x1506"),
    ("XRAM", 'Segment(name="XRAM", address=XRAM+0x0000, size=65536)', 0),
    # A struct with members whose size alone is known, and one that was taken apart.
    ("dude.at", 'Symbol(name="dude.at", address=0x1801, value=at_t(None, None))', 0x1801),
    ("dudes[1]", 'Symbol(name="dudes[1]", address=0x1815, value=dude_t(None, (None, None)))', 0x1815),
    ("dudes[1].at.y", 'Symbol(name="dudes[1].at.y", address=0x1818, size=2)', 0x1818),
    ("shot", 'Symbol(name="shot", address=0x1900, value=shot_t(-2, [[1, 2, 3], [4, 5, 6]], 1, -1, 4660, None, 5, -3, 513, [1, 2]))', 0x1900),
    ("shot.x", 'Symbol(name="shot.x", address=0x1900, value=int16(-2))', 0x1900),
    ("shot.at", 'Symbol(name="shot.at", address=0x1902, value=uint8([[1, 2, 3], [4, 5, 6]]))', 0x1902),
    ("shot.at[1]", 'Symbol(name="shot.at[1]", address=0x1905, value=uint8([4, 5, 6]))', 0x1905),
    ("( shot.at [ 2 - 1 ] ) [ val($1902, uint8) ]", 'Symbol(name="shot.at[1][1]", address=0x1906, value=uint8(5))', 0x1906),
    ("shot.up", 'Symbol(name="shot.up", address=0x1908, value=_Bool(1))', 0x1908),
    ("shot.kind", 'Symbol(name="shot.kind", address=0x1909, value=kind(-1))', 0x1909),
    ("shot.next", 'Symbol(name="shot.next", address=0x190A, value=shot_t *(4660))', 0x190A),
    ("shot.speed", 'Symbol(name="shot.speed", address=0x190C, type=float)', 0x190C),
    ("apart", 'Symbol(name="apart", address=None, value=point_t(258, None))', None),
    ("never", 'Symbol(name="never", address=None, size=2)', None),
    ("open", 'Symbol(name="open", address=0x1900, type=int16[])', 0x1900),
    ("none", 'Symbol(name="none", address=0x1900, value=int16([]))', 0x1900),
    ("deep[1][1]", 'Symbol(name="deep[1][1]", address=0x1948, value=int16([[[0, 0, 0], [0, 0, 0]], [[0, 0, 0], [0, 0, 0]]]))', 0x1948),
    # A union, by the part that has all of it, and alone in a struct.
    ("mixed", 'Symbol(name="mixed", address=0x1900, value=word_or_bytes(w=-2))', 0x1900),
    ("crate", 'Symbol(name="crate", address=0x1900, value=crate_t(word_or_bytes(w=-2)))', 0x1900),
    ("crates", 'Symbol(name="crates", address=0x1900, value=crate_t([(word_or_bytes(w=-2),), (word_or_bytes(w=513),)]))', 0x1900),
    ("val(crates)", "[((-2, [254, 255]),), ((513, [1, 2]),)]", [((-2, [254, 255]),), ((513, [1, 2]),)]),
    # A struct of cc65, of which only the size is known.
    ("sealed", 'Symbol(name="sealed", address=0x1950, size=5)', 0x1950),
    ("blip", "6208", 0x1840),
    ("point_t", "<class 'point_t'>", "point_t"),
    ("uint8 * 2", "<class 'uint8 * 2'>", "uint8 * 2"),
]
SHOT = ("val($1900, uint8 * 19) = [$FE, $FF, 1, 2, 3, 4, 5, 6, 1, $FF, $34, $12, 0, 0, $80, $3F, $D5, 1, 2]",
        "val($1940, uint16) = 258", f"val($1948, uint8 * 24) = {[0] * 24}")


def test_symbols_fail():
    errors = []
    with rp6502.Emu() as emu:
        for (*before, last), want in CASES:
            try:
                for line in before:
                    emu(line)
            except rp6502.ScriptError as e:
                errors.append(f"{line!r} fails: {e.reason}")
            try:
                emu(last)
                reason = None
            except rp6502.ScriptError as e:
                reason = e.reason
            if reason != want:
                errors.append(f"{last!r} should fail with {want!r}, not {reason!r}")
    assert not errors, "\n".join(errors)


def test_names():
    """A name alone is the object for a person, and its address for a program."""
    errors = []
    gates = [(CASTLE, 'Symbol(name="door", address=0x4008, size=1, overlay="castle")', 'Symbol(name="gate", address=0x4008, value=uint8(24), overlay="castle")'),
             (CAVE, 'Symbol(name="door", address=0x4008, size=1, overlay="castle", loaded=False)', 'Symbol(name="gate", address=0x4008, type=uint8, overlay="castle", loaded=False)')]
    with open("names.txt", "w", encoding="utf-8") as f:
        f.write("\n".join([*SHOT, *(name for name, _, _ in NAMES), *(f"{line}\ndoor\ngate" for line, _, _ in gates)]))
    ran = subprocess.run(rp6502.Emu.command("--script", "names.txt"), capture_output=True, encoding="utf-8", timeout=60)
    want = [*(shown for _, shown, _ in NAMES), *(shown for _, *both in gates for shown in both)]
    got = ran.stdout.splitlines() + [""] * len(want)
    errors += [f"it shows {g}, not {w}" for g, w in zip(got, want) if g != w]
    with rp6502.Emu() as emu:
        for line in SHOT:
            emu(line)
        for name, _, want in NAMES:
            if want is not None and emu(name) != want:
                errors.append(f"{name} is {emu(name)}, not {want}")
    assert not errors, "\n".join([*errors, ran.stderr])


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
