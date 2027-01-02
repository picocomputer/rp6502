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


def at(addr):
    """The location of what is at an address."""
    return b"\3" + addr.to_bytes(4, "little")


def split(*pieces):
    """The location of a variable that the compiler took apart: a size and an
    address for each part, or a location, or None for one that it dropped."""
    where = [b"" if place is None else place if isinstance(place, bytes) else at(place) for _, place in pieces]
    return b"".join(place + bytes((0x93, size)) for (size, _), place in zip(pieces, where))


def computed(addr):
    """300 or 0, by a byte that is 1 or 0: deref_size 1, constu 300, mul, stack_value."""
    return at(addr) + b"\x94\1\x10\xac\2\x1e\x9f"


class Program:
    def __init__(self):
        self.elf, self.dwarf, self.strings = Elf(), Dwarf(), Strings()
        self.symbols, self.rows, self.units, self.defines = [], [], {}, {}
        self.overlays = []  # as Elf.add_overlays() takes them

    def unit(self, path):
        if path not in self.units:
            self.units[path] = self.dwarf.unit(path and f"{ROOT}/{path}", f"{ROOT}/build", "clang", Dwarf.C89)
        return self.units[path]

    def define(self, name, value, path=None):
        self.defines.setdefault(name, {})[path] = value

    def variable(self, path, name, addr, size, count=None, xram=False):
        unit = self.unit(path)
        unit.add("variable", name=name, type=unit.number(size, size // count if count else None),
                 location=None if addr is None else at(addr),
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
        if self.overlays:
            self.elf.add_overlays(self.overlays, self.strings)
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
    spot = unit.add("structure_type", name="at_t", byte_size=4)
    spot.add("member", name="x", type=unit.number(2), data_member_location=0)
    spot.add("member", name="y", type=unit.number(2), data_member_location=2)
    dude = unit.add("structure_type", byte_size=5)
    dude.add("member", name="lives", type=unit.number(1), data_member_location=0)
    dude.add("member", name="at", type=spot, data_member_location=1)
    unit.add("typedef", name="dude_t", type=dude)
    unit.add("variable", name="dude", type=dude, location=at(0x1800))
    unit.add("variable", name="dudes", type=unit.array(dude, 3), location=at(0x1810))
    # A variable with the name of its struct, and a struct with the name of a
    # routine that only the symbol table has.
    player = unit.add("structure_type", name="player", byte_size=4)
    player.add("member", name="x", type=unit.number(2), data_member_location=0)
    player.add("member", name="y", type=unit.number(2), data_member_location=2)
    unit.add("variable", name="player", type=player, location=at(0x1820))
    unit.add("structure_type", name="blip", byte_size=4)
    p.symbol("blip", 0x1840)
    # What the linker dropped, which has address 0.
    p.variable("src/game.c", "never", 0, 2)
    unit.add("subprogram", name="unused", low_pc=(Dwarf.ADDR, 0), high_pc=(Dwarf.DATA4, 9))
    # Structs that the compiler took apart: hero has each part in another place,
    # foe has no y, row has its parts in order, and team has a computed one.
    pt = unit.add("structure_type", name="pt", byte_size=5)
    pt.add("member", name="x", type=unit.number(2), data_member_location=0)
    pt.add("member", name="y", type=unit.number(2), data_member_location=2)
    pt.add("member", name="l", type=unit.number(1), data_member_location=4)
    for name, pieces in dict(
        hero=[(2, 0x1850), (2, 0x1860), (1, 0x1855)],
        foe=[(2, 0x1870), (2, None), (1, 0x1875)],
        row=[(2, 0x1880), (2, 0x1882), (1, 0x1884)],
        team=[(2, computed(0x1890)), (2, 0x1892), (1, 0)],
        tail=[(2, 0x18A0), (2, 0x18A2)],
    ).items():
        unit.add("variable", name=name, type=pt, location=split(*pieces))
    unit.add("variable", name="hits", type=unit.array(unit.number(1), 4), location=split((1, 0x18B0), (3, 0x18B4)))
    unit.add("variable", name="speed", type=unit.number(2), location=computed(0x18C0))
    unit.add("variable", name="merged", type=unit.number(2), location=at(0x18C0) + b"\x23\4")
    # Bit fields, and members of a union without a name.
    either = unit.add("union_type", byte_size=2)
    either.add("member", name="w", type=unit.number(2), data_member_location=0)
    either.add("member", name="c", type=unit.array(unit.number(1), 2), data_member_location=0)
    bits = unit.add("structure_type", name="bits_t", byte_size=6)
    bits.add("member", name="a", type=unit.number(1), data_member_location=0)
    bits.add("member", name="f", type=unit.number(1), bit_size=5, data_bit_offset=11)
    bits.add("member", name="g", type=unit.number(2), bit_size=9, data_bit_offset=17)
    bits.add("member", type=either, data_member_location=4)
    unit.add("variable", name="bits", type=bits, location=at(0x18D0))
    # The same with its union in another place.
    unit.add("variable", name="far", type=bits, location=split((4, 0x18E0), (2, 0x18F0)))
    # The types of C, which say more than a size.
    int16 = unit.add("base_type", name="int", encoding=5, byte_size=2)
    uint8 = unit.add("base_type", name="unsigned char", encoding=8, byte_size=1)
    either = unit.add("union_type", byte_size=2)
    either.add("member", name="w", type=int16, data_member_location=0)
    either.add("member", name="c", type=unit.array(uint8, 2), data_member_location=0)
    grid = unit.add("array_type", type=uint8)
    grid.add("subrange_type", count=2)
    grid.add("subrange_type", count=3)
    kind = unit.add("enumeration_type", name="kind", byte_size=1)
    kind.add("enumerator", name="NONE", const_value=-1)
    kind.add("enumerator", name="ROCK", const_value=1)
    shot = unit.add("structure_type", byte_size=19)
    shot_t = unit.add("typedef", name="shot_t", type=shot)
    shot.add("member", name="x", type=int16, data_member_location=0)
    shot.add("member", name="at", type=grid, data_member_location=2)
    shot.add("member", name="up", type=unit.add("base_type", name="_Bool", encoding=2, byte_size=1),
             data_member_location=8)  # fmt: skip
    shot.add("member", name="kind", type=kind, data_member_location=9)
    shot.add("member", name="next", type=unit.add("pointer_type", type=shot_t, byte_size=2), data_member_location=10)
    shot.add("member", name="speed", type=unit.add("base_type", name="float", encoding=4, byte_size=4),
             data_member_location=12)  # fmt: skip
    shot.add("member", name="low", type=uint8, bit_size=4, data_bit_offset=128)
    shot.add("member", name="high", type=int16, bit_size=4, data_bit_offset=132)
    shot.add("member", type=either, data_member_location=17)
    unit.add("variable", name="shot", type=shot_t, location=at(0x1900))
    unit.add("variable", name="open", type=unit.array(int16, None), location=at(0x1900))
    deep = unit.add("array_type", type=int16)
    for count in 2, 2, 2, 2, 3:
        deep.add("subrange_type", count=count)
    unit.add("variable", name="deep", type=deep, location=at(0x1900))
    unit.add("variable", name="none", type=unit.array(int16, 0), location=at(0x1900))
    unit.add("variable", name="sealed", type=unit.add("structure_type", byte_size=5), location=at(0x1950))
    point = unit.add("structure_type", name="point_t", byte_size=4)
    point.add("member", name="x", type=int16, data_member_location=0)
    point.add("member", name="y", type=int16, data_member_location=2)
    # A union with a name.
    either = unit.add("union_type", name="word_or_bytes", byte_size=2)
    either.add("member", name="w", type=int16, data_member_location=0)
    either.add("member", name="c", type=unit.array(uint8, 2), data_member_location=0)
    crate = unit.add("structure_type", name="crate_t", byte_size=2)
    crate.add("member", name="only", type=either, data_member_location=0)
    unit.add("variable", name="mixed", type=either, location=at(0x1900))
    unit.add("variable", name="crates", type=unit.array(crate, 2), location=at(0x1900))
    unit.add("variable", name="crate", type=crate, location=at(0x1900))
    unit.add("variable", name="apart", type=point, location=split((2, 0x1940), (2, None)))
    # Two overlays that take turns, where castle has other bytes than cave. The
    # test pokes one or the other there.
    level = dict(name="level", region=True, overlay=None, holder=None, start=0x4000, end=0x4020, xram=False)
    p.overlays.append(level)
    for name, first in ("castle", 0x10), ("cave", 0x80):
        home = p.elf.add(name.upper(), bytes(range(first, first + 32)), flags=Elf.ALLOC | Elf.EXEC, addr=0x4000)
        p.rows.append((home, 0, (name, "level")))
        p.overlays.append(dict(level, name=name, region=False, holder=0))
        p.units[name] = unit = p.dwarf.unit("levels.asm", ROOT, "rp6asm.py")
        door = {"castle": "door", "cave": "bats"}[name]
        unit.add("variable", name=door, type=unit.number(1), location=at(0x4008))
        if name == "castle":
            char = unit.add("base_type", name="char", encoding=8, byte_size=1)
            unit.add("variable", name="gate", type=char, location=at(0x4008))
            brick = unit.add("structure_type", name="Brick", byte_size=2)
            brick.add("member", name="x", type=char, data_member_location=0)
            brick.add("member", name="y", type=char, data_member_location=1)
            unit.add("variable", name="castle.wall", type=unit.array(brick, 3), location=at(0x4010))
            # Another name for that place.
            unit.add("variable", name="bricks", type=unit.array(brick, 3), location=at(0x4010), artificial=1)
            # A name of castle where the overlay inside it is, as one of a segment that overlays share.
            unit.add("variable", name="castle.lobby", type=unit.number(1), location=at(0x4101))
    # An overlay inside castle, which is looked for only while castle is loaded. What is in it has the path of
    # castle before its name.
    home = p.elf.add("castle.HALL", bytes(range(0x40, 0x48)), flags=Elf.ALLOC | Elf.EXEC, addr=0x4100)
    p.rows.append((home, 0, ("castle.hall", None)))
    p.overlays.append(dict(level, name="castle.hall", region=False, overlay=1, start=0x4100, end=0x4108))
    p.units["castle.hall"] = unit = p.dwarf.unit("levels.asm", ROOT, "rp6asm.py")
    unit.add("variable", name="castle.torch", type=unit.number(1), location=at(0x4102))
    # The same in cave, with other bytes and its torch elsewhere.
    home = p.elf.add("cave.HALL", bytes(range(0x60, 0x68)), flags=Elf.ALLOC | Elf.EXEC, addr=0x4100)
    p.rows.append((home, 0, ("cave.hall", None)))
    p.overlays.append(dict(level, name="cave.hall", region=False, overlay=2, start=0x4100, end=0x4108))
    p.units["cave.hall"] = unit = p.dwarf.unit("levels.asm", ROOT, "rp6asm.py")
    unit.add("variable", name="cave.torch", type=unit.number(1), location=at(0x4104))
    return p


def other():
    p = Program()
    p.define("SPOT", 0x2000)
    # Numbers of C that are as large as they get, with no unit of assembly beside them.
    unit = p.unit("src/game.c")
    kinds = {}
    for name, kind, encoding, size, addr in [
        ("big", "unsigned long long", 7, 8, 0x1E00), ("low", "long long", 5, 8, 0x1E08), ("half", "unsigned long", 7, 4, 0x1E10),
    ]:  # fmt: skip
        kinds[name] = unit.add("base_type", name=kind, encoding=encoding, byte_size=size)
        unit.add("variable", name=name, type=kinds[name], location=at(addr))
    bits = unit.add("structure_type", name="bits", byte_size=8)
    bits.add("member", name="full", type=kinds["big"], bit_size=64, data_bit_offset=0)
    unit.add("variable", name="bits", type=bits, location=at(0x1E18))
    return p


for write in adventure, other:
    write().write(os.path.join(sys.argv[1], write.__name__ + ".elf"))
