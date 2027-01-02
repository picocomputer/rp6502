#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

import argparse
import os
import struct
import sys
from pathlib import Path
from unittest import mock

import rp6502

# MBUF_SIZE in src/host/pico/ria/sys/mbuf.h is the size of mbuf, the buffer
# the monitor reads each record into.
MBUF_SIZE = 1024


def check(scratch):
    fails = []

    def fail(msg):
        fails.append(msg)
        print(f"rom_tool: {msg}", file=sys.stderr)

    prog = bytes((i * 13 + 7) & 0xFF for i in range(3000))
    xram = bytes((i * 7 + 3) & 0xFF for i in range(600))
    rom = rp6502.ROM()
    rom.add_binary_data(prog, 0x0300)
    rom.add_binary_data(xram, 0x10000)
    rom.add_asset("help", b"a named asset\n")
    rom.add_reset_vector(0x0300)

    path = Path(scratch) / "rom_tool_check.rp6502"
    rom.write(path)

    back = rp6502.ROM()
    back.add_rom_file(str(path))
    if back.data != rom.data:
        fail("the reader did not reproduce the writer's memory image")
    if back.assets != rom.assets:
        fail(f"named assets did not survive: {back.assets}")
    if not back.has_reset_vector():
        fail("the reset vector did not survive")

    merged = rp6502.ROM()
    merged.add_rom_file(str(path))
    merged_path = Path(scratch) / "rom_tool_merged.rp6502"
    merged.write(merged_path)
    again = rp6502.ROM()
    again.add_rom_file(str(merged_path))
    if again.data != rom.data:
        fail("a merged image did not reproduce the original")

    body = path.read_bytes().split(b"\n", 1)[1]
    env_path = Path(scratch) / "rom_tool_env.rp6502"
    env_path.write_bytes(b"#!/usr/bin/env rp6502-emu\r\n" + body)
    env = rp6502.ROM()
    env.add_rom_file(str(env_path))
    if env.data != rom.data:
        fail("an executable shebang naming rp6502 was not read as a ROM")

    sh_path = Path(scratch) / "rom_tool_sh.rp6502"
    sh_path.write_bytes(b"#!/bin/sh\r\n" + body)
    try:
        rp6502.ROM().add_rom_file(str(sh_path))
    except rp6502.ROMException:
        pass
    else:
        fail("a shebang not naming rp6502 was accepted")

    addr, data = rom.next_rom_data(0)
    while data is not None:
        if len(data) > MBUF_SIZE:
            fail(f"chunk at ${addr:05X} is {len(data)} bytes, over MBUF_SIZE")
        if (addr >> 16) != ((addr + len(data) - 1) >> 16):
            fail(f"chunk at ${addr:05X} crosses a 64K boundary")
        addr += len(data)
        addr, data = rom.next_rom_data(addr)

    dup = rp6502.ROM()
    dup.add_binary_data(b"\1\2\3\4", 0x0300)
    try:
        dup.add_binary_data(b"\5\6", 0x0301)
    except rp6502.ROMException:
        pass
    else:
        fail("overlapping records were accepted")

    return fails


CC65 = """\
file\tid=0,name="a.c",mod=0
file\tid=1,name="b.s",mod=1
file\tid=2,name="ram.inc",mod=1
file\tid=3,name="../up.c",mod=2
line\tid=0,file=1,line=7
line\tid=1,file=1,line=8,span=0
line\tid=2,file=2,line=4
line\tid=3,file=1,line=9
mod\tid=0,name="a.o",file=0
mod\tid=1,name="b.o",file=1
mod\tid=2,name="up.o",file=3
scope\tid=0,name="",mod=0
scope\tid=1,name="",mod=1
scope\tid=2,name="",mod=2
seg\tid=0,name="BSS",start=0x001000,size=0x001E,type=rw
seg\tid=1,name="CODE",start=0x000200,size=0x0007,type=ro
span\tid=0,seg=1,start=0,size=1
sym\tid=0,name="_pts",scope=0,val=0x1000,seg=0,type=lab
sym\tid=1,name="_one",scope=0,val=0x1014,seg=0,type=lab
sym\tid=2,name="_byte",scope=0,val=0x1015,seg=0,type=lab
sym\tid=3,name="LINNUM",scope=1,def=2,val=0x1016,seg=0,type=lab
sym\tid=4,name="loop",scope=1,def=0,val=0x200,seg=1,type=lab
sym\tid=5,name="msg",scope=1,def=3,val=0x201,seg=1,size=6,type=lab
sym\tid=6,name="_far",scope=2,val=0x1018,seg=0,type=lab
"""


def declared(elf):
    """Where each Die at the top of a unit says that it is defined: the file
    that its number has in the line number program of the unit, and the line."""
    lines, found = getattr(elf.section(".debug_line"), "data", b""), {}

    def texts(at):
        """The strings of a table of directories or of files: the count of
        the forms of an entry, the forms, the count of the entries, and of
        each a string and what the other forms have, a byte each."""
        forms = lines[at]
        at += 1 + 2 * forms
        count, out = lines[at], []
        at += 1
        for _ in range(count):
            end = lines.index(0, at)
            out.append(lines[at:end].decode())
            at = end + forms
        return out, at

    for unit in rp6502.Dwarf.read(elf):
        files = []
        if "stmt_list" in unit.attributes:
            at = unit.attributes["stmt_list"] + 17  # the fixed part, up to the count of the opcodes
            _, at = texts(at + lines[at])
            files, _ = texts(at)
        for die in unit.children:
            if "decl_line" in die.attributes:
                number = die.attributes["decl_file"]
                file = files[number] if number < len(files) else None
                found[die.attributes["name"]] = file, die.attributes["decl_line"]
    return found


def linked(name):
    """An Elf with what clang and lld write of variables. DW_OP_addrx takes
    its addresses from the table in .debug_addr."""
    elf, dwarf = rp6502.Elf(), rp6502.Dwarf()
    unit = dwarf.unit(name, "/build", "clang", rp6502.Dwarf.C89)
    byte, word = unit.number(1), unit.number(2)
    union = unit.add("union_type", byte_size=2)
    union.add("member", name="w", type=word, data_member_location=0)
    union.add("member", name="b", type=unit.array(byte, 2), data_member_location=0)
    form = unit.add("structure_type", name="hero_t", byte_size=8)
    form.add("member", name="x", type=word, data_member_location=0)
    form.add("member", name="y", type=word, data_member_location=2)
    form.add("member", type=union, data_member_location=4)
    form.add("member", name="low", type=word, bit_size=3, data_bit_offset=48)
    form.add("member", name="high", type=word, bit_size=5, data_bit_offset=56)
    # In place(), a letter is DW_OP_addrx of an address of the table, and a
    # number DW_OP_piece.
    table = {"z": 0, "a": 0x1500, "b": 0x1502, "c": 0x1510}
    elf.append(".debug_addr", struct.pack("<2I4I", 20, 0x00040005, *table.values()))

    def place(text):
        return b"".join(
            b"\x93" + bytes([int(word)]) if word.isdigit() else b"\xa1" + bytes([list(table).index(word)])
            for word in text.split()
        )

    for variable, location in (
        ("whole", place("a")),
        ("joined", place("a 2 b 6")),
        ("split", place("a 2 c 2 b 4")),
        ("hole", place("2 b 2 4")),
        ("short", place("a 2 b 2")),
        ("dropped", place("z")),
        ("offset", place("a") + b"\x23\4"),
        # deref_size 1, constu 300, mul, stack_value
        ("computed", place("a") + b"\x94\1\x10\xac\2\x1e\x9f"),
        ("partly", place("a") + b"\x94\1\x9f\x93\2" + place("c 2 b 4")),
    ):
        unit.add("variable", name=variable, type=form, location=location)
    unit.add("subprogram", name="unused", low_pc=(rp6502.Dwarf.ADDR, 0), high_pc=(rp6502.Dwarf.DATA4, 9))
    unit.add("subprogram", name="hero_t", low_pc=(rp6502.Dwarf.ADDR, 0x300), high_pc=(rp6502.Dwarf.DATA4, 9))
    dwarf.add_to(elf)
    return elf


def check_symbols(scratch):
    fails = []

    def same(what, found, wanted):
        if found != wanted:
            fails.append(what)
            print(f"rom_tool: {what} is {found!r}, not {wanted!r}", file=sys.stderr)

    def look(symbols, text):
        try:
            return symbols[text]
        except KeyError as e:
            return e.args[0].partition(" is not in ")[2] or e.args[0]

    symbols = rp6502.Symbols(linked("/project/src/a.c"))
    apart, gone = "memory as it is declared", "the linked program"
    for name, wanted in {
        "whole": 0x1500, "whole.y": 0x1502, "offset.y": 0x1506, "joined": 0x1500, "joined.y": 0x1502,
        # catches: the address of the first piece for all of them
        "split": apart, "split.x": 0x1500, "split.y": 0x1510, "split.w": 0x1502, "split.high": 0x1505,
        "hole": apart, "hole.x": apart, "hole.y": 0x1502, "hole.w": apart,
        # catches: a location that ends before the variable does
        "short": apart, "short.y": 0x1502, "short.w": apart,
        # catches: the bytes that a value is computed from, for the value
        "computed": apart, "computed.x": apart, "partly.x": apart, "partly.y": 0x1510,
        # catches: the address 0 that the linker gives to what it drops
        "dropped": gone, "dropped.y": gone, "unused": gone,
        # catches: a member that has only a bit offset, or is of a union without a name
        "whole.low": 0x1506, "whole.high": 0x1507, "whole.b": 0x1504,
        # catches: a struct behind the routine of its name
        "hero_t": 0x300, "hero_t.b": 4, "hero_t.high": 7,
    }.items():  # fmt: skip
        same(name, look(symbols, name), wanted)
    for name, wanted in {"split": 8, "dropped": 8, "whole.b": 2}.items():
        same(f"sizeof({name})", symbols.sizeof(name), wanted)

    # catches: elements of a size that no number has, an array of one, and no
    # size for a variable of a source that is outside the project folder
    path = os.path.join(scratch, "rom_tool.dbg")
    Path(path).write_text(CC65)
    sizes = {"pts": {"a.c": (20, 4)}, "one": {"a.c": (1, 1)}, "byte": {"a.c": (1, None)},
             "far": {"../up.c": (6, 3)}}  # fmt: skip
    elf = rp6502.Elf(rp6502.Cc65(path, sizes, os.path.realpath(scratch)).write_to().to_bytes())
    symbols = rp6502.Symbols(elf)
    same("countof in cc65", [symbols.lines[n][0][3:5] for n in sizes], [(20, 4), (1, 1), (1, None), (6, 3)])
    # catches: bytes among the code without the size that the linker tells
    same("size in cc65", symbols.sizeof("msg"), 6)
    # catches: no place for what a file with no code defines, the line of the
    # code after a label for the line of the label, and the file of the unit
    # for one that it includes
    same("defined in cc65", declared(elf), {"LINNUM": ("ram.inc", 4), "loop": ("b.s", 7), "msg": ("b.s", 9)})

    # catches: other paths for the variables than for the #defines, in a
    # project that is opened through a link
    if os.name != "nt":
        link = os.path.join(scratch, "rom_tool_link")
        if not os.path.islink(link):
            os.symlink(".", link)
        source = os.path.join(link, "src", "a.c")
        path, out = os.path.join(scratch, "rom_tool.in.elf"), os.path.join(scratch, "rom_tool.elf")
        Path(path).write_bytes(linked(source).to_bytes())
        # No compiler: what it would tell of the source.
        told = {"_sources": lambda *_: [({"directory": scratch, "file": source}, [])],
                "_read_source": lambda *_: ([("N", 5)], {}, [], [])}  # fmt: skip
        with mock.patch.multiple(rp6502.Symbols, **told):
            rp6502.Symbols.build(path, out, "", "", scratch, [], link)
        symbols = rp6502.Symbols(out)
        same("src/a.c/N", look(symbols, "src/a.c/N"), 5)
        same("src/a.c/whole", look(symbols, "src/a.c/whole"), 0x1500)
        same("the paths", {s.path for lines in symbols.lines.values() for s in lines}, {None, "src/a.c"})
    return fails


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--scratch", required=True,
                    help="directory to write throwaway images into")
    a = ap.parse_args()
    fails = check(a.scratch) + check_symbols(a.scratch)
    if fails:
        return 1
    print("rom_tool: writer and reader agree, chunks fit MBUF_SIZE, names are where they are")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
