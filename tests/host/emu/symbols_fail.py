#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Each way a name or an expression can fail ends the run with its own
message. A failure ends the run, so each case gets its own emulator. The
lookups in Python's rp6502.Symbols give the same values and messages as
the emulator's."""

import sys

import rp6502

# Lookups in adventure.elf, as (form, text, message): "" is a plain name.
# The emulator fails each with the message, as Python's KeyError does.
LOOKUPS = [
    ("", "LEVELS",
     "ambiguous name 'LEVELS': src/shop.c/LEVELS src/upgrades.c/LEVELS"),
    ("", "events",
     "ambiguous name 'events': src/game.c/events src/main.c/events"),
    ("address", "events",
     "ambiguous name 'events': src/game.c/events src/main.c/events"),
    ("sizeof", "hit", "ambiguous name 'hit': src/game.c/hit src/sound.c/hit"),
    ("countof", "hit", "ambiguous name 'hit': src/game.c/hit src/sound.c/hit"),
    ("countof", "events", "countof(events): events is not an array"),
    ("countof", "src/game.c/hit", "countof(src/game.c/hit): hit is not an array"),
    ("address", "XRAM_PSG", "address(XRAM_PSG): XRAM_PSG is a #define"),
    ("define", "table", "define(table): table is not a #define"),
    ("sizeof", "main", "sizeof(main): main has no size"),
    ("countof", "stdout", "countof(stdout): stdout is not an array"),
    ("", "gone", "gone is not in the linked program"),
    ("address", "gone", "address(gone): gone is not in the linked program"),
    ("sizeof", "src/shop.c/nope", "unknown name 'src/shop.c/nope'"),
    ("define", "src/other.c/LEVELS", "unknown name 'src/other.c/LEVELS'"),
    ("", "both", "ambiguous name 'both': src/game.c/both"),
    ("", "L0010", "ambiguous name 'L0010'"),
    ("", "XRAM_PSGG", "unknown name 'XRAM_PSGG'"),
    ("", "dude.name", "unknown name 'dude.name'"),
    ("", "dude_t", "unknown name 'dude_t'"),
    ("define", "dude.at", "define(dude.at): dude.at is not a #define"),
    ("", "hero", "hero is not in memory as it is declared"),
    ("address", "hero", "address(hero): hero is not in memory as it is declared"),
    ("", "foe.y", "foe.y is not in memory as it is declared"),
    ("", "team.x", "team.x is not in memory as it is declared"),
    ("", "tail", "tail is not in memory as it is declared"),
    ("", "hits", "hits is not in memory as it is declared"),
    ("", "speed", "speed is not in memory as it is declared"),
    ("", "never", "never is not in the linked program"),
    ("address", "unused", "address(unused): unused is not in the linked program"),
    ("", "player.z", "unknown name 'player.z'"),
]

# Lookups that work, as (form, text, value).
FOUND = [
    ("sizeof", "table", 14), ("countof", "table", 7),
    ("sizeof", "src/sound.c/hit", 8), ("countof", "src/sound.c/hit", 8),
    ("sizeof", "src/game.c/hit", 1), ("define", "src/shop.c/LEVELS", 3),
    ("define", "src/upgrades.c/LEVELS", 5), ("sizeof", "events", 1),
    ("address", "src/game.c/events", 0x1700), ("", "src/main.c/events", 0x1701),
    ("address", "table", 0x1500), ("define", "both", 0x10),
    ("address", "both", 0x1600), ("sizeof", "gone", 6), ("countof", "gone", 3),
    ("sizeof", "src/main.c/table", 14), ("define", "src/any.c/XRAM_PSG", 0x1200),
    ("address", "src/x.c/stdout", 0x1400), ("", "stdout", 0x1400),
    ("", "NEG", -20), ("", "src/shop.c/LEVELS", 3),
    ("", "dude.lives", 0x1800), ("", "dude.at.y", 0x1803), ("sizeof", "dude.at", 4),
    ("", "dude_t.at.y", 3), ("define", "at_t.y", 2), ("", "dude.size", 5),
    ("", "dude_t.at.size", 4), ("", "dudes.at", 0x1811), ("", "dudes.size", 15),
    ("countof", "dudes", 3), ("address", "src/game.c/dude.at.x", 0x1801),
    ("", "player.y", 0x1822), ("", "blip", 0x1840), ("", "hero.y", 0x1860),
    ("", "foe.l", 0x1875), ("", "row", 0x1880), ("", "bits.g", 0x18D2),
    ("", "bits.w", 0x18D4), ("", "gone.size", 6),
]


def shown(form, text):
    """The lookup as a script writes it."""
    return f"{form}({text})" if form else f"({text})"


CASTLE = "poke uint8($4000) " + " ".join(str(0x10 + i) for i in range(32))
CAVE = "poke uint8($4000) " + " ".join(str(0x80 + i) for i in range(32))

# The lines to send, and the message the last one fails with.
CASES = [
    (["poke xram.uint8(XRAM_PSGG) $00"], "unknown name 'XRAM_PSGG'"),
    (["poke xram.uint8(XRAM_DATA_TAB + 6 / 2) $01"],
     "xram.uint8(XRAM_DATA_TAB + 6 / 2): floats are not allowed, use //"),
    (["poke xram.uint8($1000) (1.5 * 2)"], "1.5 * 2: floats are not allowed"),
    (["expect XRAM_PSG // 0"], "XRAM_PSG // 0 divides by zero"),
    (["poke xram.uint8($1000) (1 << 63)"], "1 << 63 overflows 64 bits"),
    (["poke xram.uint8($1000) (2 ** -1)"], "2 ** -1: floats are not allowed"),
    (["poke xram.uint8($1000) (1 << -1)"], "1 << -1 shifts by a negative count"),
    (["expect XRAM_PSG +"], "bad expression 'XRAM_PSG +'"),
    (["poke xram.uint8(XRAM_PSG + 4 $00"],
     "missing ) in 'xram.uint8(XRAM_PSG + 4 $00'"),
    (["press NOPE"], "unknown key 'NOPE'"),
    # A character in single quotes is a number, and its space, parenthesis or #
    # ends no word.
    (["poke uint8($1000) 'h' ' ' ')' '#' '\\'' # these", "peek uint8($1000) 104 32 41 35 39",
      "expect uint8($1003) == '#' # this", "wait uint8($1002) == ')' 1", "expect 'text'"],
     "'text': single quotes hold one ASCII character"),
    (["expect nope == '('"], "unknown name 'nope'"),
    (["poke uint8($1000) ('((')"], "('(('): single quotes hold one ASCII character"),
    # A path is only for the text of a lookup. Outside one, / divides.
    (["expect src/game.c/events"],
     "src/game.c/events: floats are not allowed, use //"),
    (["expect sizeof(table"], "missing ) in 'sizeof(table'"),
    (["expect 1 + sizeof( )"], "bad expression '1 + sizeof( )'"),
    # A number in memory says its size, and its memory.
    (["poke $1000 1"], "poke wants a number in memory, such as uint8(lives), not '$1000'"),
    (["poke uint8($1000)"], "poke wants the numbers to write"),
    (["poke uint8($1000) 256"], "256 does not fit in 8 bits"),
    (["poke int16($1000) -32769"], "-32769 does not fit in 16 bits"),
    (["poke uint16($FFFF) 1"], "address 65535 is outside memory"),
    (["poke uint16(-1) 1"], "address -1 is outside memory"),
    (["poke uint16($FEFE) 1 2"], "$FF00 is unassigned"),
    (["poke xram.uint16($FFFE) 1 2"], "this runs past the end of memory"),
    (["poke uint16($1000) 1 2 -3", "peek int16($1000) 1 2 -4"], "$1000+2 is -3, expected -4"),
    (["poke uint16($1000) 436", "expect uint16($1000) == 437"],
     "expected uint16($1000) == 437; it is 436 == 437"),
    (["poke uint8($1000) 0", "expect uint8($1000)"], "expected uint8($1000); it is 0"),
    (["expect canvas.width == 640", "expect canvas.height == 1"],
     "expected canvas.height == 1; it is 480 == 1"),
    (["poke uint8($1000) 7", "expect-not uint8($1000) > 5"], "did not expect uint8($1000) > 5"),
    (["poke uint8($1000) 7", "wait uint8($1000) < 3 2"],
     "timed out waiting for uint8($1000) < 3; it is 7 < 3"),
    (["expect bus.uint8($1000) == 1"], "bus is only for poke"),
    (["expect rom.uint8($1000) == 1"], "unknown memory 'rom'"),
    (["expect uint8(tiles) == 1"], "tiles is in XRAM"),
    (["expect xram.uint8(table + 2) == 1"], "table is not in XRAM"),
    (["expect uint8(uint16(tiles)) == 1"], "tiles is in XRAM"),
    # What is in an overlay is there only while that is loaded.
    ([CAVE, "expect uint8(door) == $18"], "castle is not loaded"),
    ([CAVE, "expect castle.uint8($4008) == $18"], "castle is not loaded"),
    ([CASTLE, "expect castle.uint8(bats) == 1"], "bats is not in castle"),
    ([CASTLE, "expect castle.uint8(table) == 1"], "table is not in castle"),
    (["wait at tiles"], "tiles is in XRAM"),
    (["wait at $1000 2"], "timed out waiting for the program to reach $1000"),
] + [([f"expect {shown(form, text)}"], message) for form, text, message in LOOKUPS]


def test_symbols_fail():
    errors = []
    for (*before, last), want in CASES:
        with rp6502.Emu() as emu:
            for line in before:
                emu.cmd(line)
            reason = emu.fails(last).reason
        if reason != want:
            errors.append(f"{last!r} should fail with {want!r}, not {reason!r}")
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
    errors = check(sym, FOUND, LOOKUPS)
    # A plain name with one value is in the dict, and only such a name.
    if "table" not in sym or "LEVELS" in sym or "gone" in sym:
        errors.append(f"the dict holds {sorted(sym)}")
    assert not errors, "\n".join(errors)


def test_both():
    test_symbols_fail()
    test_symbols_python()


TESTS = {"symbols_fail": test_both}
TESTS[sys.argv.pop(1)]()
