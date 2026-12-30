#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Writes the ELF files of the symbols tests: symbols_elf.py <folder>. They are
beside copies of adventure.rp6502 there, which is no program of theirs, so
each name is where a test wants it."""

import os
import sys

from rp6502 import Dwarf, Elf, Strings

ROOT = "/project"


class Program:
    def __init__(self):
        self.elf, self.dwarf, self.strings = Elf(), Dwarf(), Strings()
        self.symbols, self.rows, self.units, self.defines = [], [], {}, {}

    def unit(self, path):
        if path not in self.units:
            self.units[path] = self.dwarf.unit(path and f"{ROOT}/{path}", f"{ROOT}/build", "clang", Dwarf.C89)
        return self.units[path]

    def define(self, name, value, path=None):
        self.defines.setdefault(name, {})[path] = value

    def variable(self, path, name, addr, size, count=None, xram=False):
        unit = self.unit(path)
        unit.add("variable", name=name, type=unit.number(size, size // count if count else None),
                 location=None if addr is None else b"\3" + addr.to_bytes(4, "little"),
                 address_class=1 if xram else None)  # fmt: skip

    def symbol(self, name, value, section=Elf.ABSOLUTE):
        self.symbols.append(Elf.Symbol(name, value, 0, None, section))

    def write(self, path):
        # Only a value that has a source goes in the unit of that source.
        for name, values in self.defines.items():
            for source, value in values.items():
                key = "define", source
                if key not in self.units:
                    self.units[key] = self.dwarf.unit(source, ROOT, "rp6502.py", Dwarf.C89)
                self.units[key].add("constant", name=name, const_value=value)
        self.dwarf.add_to(self.elf)
        self.elf.add_memory(
            [(home, xram, names, (self.units[names[0]].at if names[0] else 0xFFFFFFFF, 0xFFFFFFFF))
             for home, xram, names in self.rows], self.strings)  # fmt: skip
        self.elf.add_symbols(self.symbols, self.strings)
        with open(path, "wb") as f:
            f.write(self.elf.to_bytes())


def adventure():
    p = Program()
    for name, value in dict(HID_A=4, INT64_MAX=2**63 - 1, INT64_MIN=-(2**63), NEG=-20, SPOT=0x1000,
                            XRAM_DATA_TAB=0x1100, XRAM_PSG=0x1200, both=0x10).items():  # fmt: skip
        p.define(name, value)
    p.define("LEVELS", 3, "src/shop.c")
    p.define("LEVELS", 5, "src/upgrades.c")
    p.symbol("L0010", 0x66F)
    p.symbol("L0010", 0x671)
    p.symbol("main", 0x210)
    p.symbol("draw.image", 0x1300)  # a static of a function, as llvm-mos names it
    p.variable("src/game.c", "both", 0x1600, 4, 2)
    p.variable("src/game.c", "table", 0x1500, 14, 7)
    p.variable("src/game.c", "stdout", 0x1400, 2)
    p.variable("src/game.c", "events", 0x1700, 1)
    p.variable("src/main.c", "events", 0x1701, 1)
    p.variable("src/game.c", "gone", None, 6, 3)
    p.variable("src/game.c", "hit", 0x1710, 1)
    p.variable("src/sound.c", "hit", 0x1720, 8, 8)
    p.variable("src/game.c", "tiles", 0x3000, 4, 2, xram=True)
    # A struct with one inside, and an array of it.
    unit = p.unit("src/game.c")
    at = unit.add("structure_type", name="at_t", byte_size=4)
    at.add("member", name="x", type=unit.number(2), data_member_location=0)
    at.add("member", name="y", type=unit.number(2), data_member_location=2)
    dude = unit.add("structure_type", byte_size=5)
    dude.add("member", name="lives", type=unit.number(1), data_member_location=0)
    dude.add("member", name="at", type=at, data_member_location=1)
    unit.add("typedef", name="dude_t", type=dude)
    unit.add("variable", name="dude", type=dude, location=b"\3" + (0x1800).to_bytes(4, "little"))
    unit.add("variable", name="dudes", type=unit.array(dude, 3), location=b"\3" + (0x1810).to_bytes(4, "little"))
    # Two overlays that take turns, where castle has other bytes than cave. The
    # test pokes one or the other there.
    for name, first in ("castle", 0x10), ("cave", 0x80):
        home = p.elf.add(name.upper(), bytes(range(first, first + 32)), flags=Elf.ALLOC | Elf.EXEC, addr=0x4000)
        p.rows.append((home, 0, (name, "level")))
        p.units[name] = unit = p.dwarf.unit("levels.asm", ROOT, "rp6asm.py")
        door = {"castle": "door", "cave": "bats"}[name]
        unit.add("variable", name=door, type=unit.number(1), location=b"\3" + (0x4008).to_bytes(4, "little"))
    return p


def other():
    p = Program()
    p.define("SPOT", 0x2000)
    return p


for write in adventure, other:
    write().write(os.path.join(sys.argv[1], write.__name__ + ".elf"))
