#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The numbers a MiSTer bitstream and its boot.rom must agree on.
#
# REG_VERSION is the register layout and the memory map that the
# bitstream and the firmware share. It is composed: the machine's half,
# MACHINE_VERSION in src/host/fpga/gen/version.py, covers wiring, soc and
# what every FPGA host shares, and HOST_VERSION here covers the MiSTer's
# own: mister_core's host window at 0x80000000, laid out in sw/bridge.h,
# and fpga_host.h. Raise HOST_VERSION when one of those moves, changes
# meaning or is added and the firmware uses it. The bitstream shows the
# value in a register, and the firmware compares it with its own before
# it uses any other register.
#
# SS_BASE and SS_SLOT are the savestates' four slots in the DDR3, which
# CONF_STR gives Main as SS<base>:<size> (SS_CONF) and Main mirrors to
# their files: slot n, of SS_SLOT bytes, at SS_BASE + n * SS_SLOT.
# The firmware's savestate, with the slot's 8-byte header, must fit in
# one, which its save checks.
#
# DCON_BASE and DCON_MAX are the debug console's place in the DDR3, which
# the soft CPU reaches through the host window's window 6 (sw/bridge.h),
# DCON_MAX bytes from DCON_BASE, and src/core/dcon_remote.py maps on
# MiSTer's Linux: the block of src/core/com/dcon.h, at its start, in a
# firmware built with RP6502_CONSOLE_DEBUG. It is clear of the savestate
# slots, which Main zeroes at each Load ROM, and of what Linux and Main
# use, so it is kept through a reload of the core, and a tool that asks
# for pacing and reloads the core captures its start. mister_core reaches
# no DDR3 but the slots and this.
#
# TZ_CONF is the OSD's time zone, CONF_STR entries on the Settings page,
# P1, from core/def/tz.def: a Region, O at TZ_REGION_BITS, whose first
# value is Etc/UTC, the list's first zone, on its own, and then each
# region the rest of the zones name before their first slash, in the order
# they first come; and a City for each of those regions, O at the shared
# TZ_CITY_BITS, listing its zones by what follows that slash (the whole
# name when there is none) in their order. Region n's City is h<n>: Main
# shows it only while status_menumask bit n is set, which sw/hps.c sets
# from the Region, so the OSD shows the one City of the region picked. A
# status of 0 is Etc/UTC. The firmware takes the zone from the two, a
# region's zones in a run in tz.def, its first when the City is past its
# list, as Main shows such a value, and Etc/UTC when the Region is. Main
# holds an entry to 2048 bytes (user_io_get_confstr's buffer) and the
# whole string to 10240 (cfgstr), an O entry to 9 bits
# (user_io_status_bits), and status_menumask to 16 bits (hps_io's
# UIO_GET_OSDMASK). Bit 0 of it is the savestates', so the regions' bits
# are 1 to 15. The OSD's line is 28 columns, and menu.cpp shows a value
# whole and cuts the entry's label to make room, so a name of TZ_NAME_MAX,
# which leaves the label its first column and a colon, shows whole.
#
# CREDITS_CONF is the OSD's credits, pages of text after Settings, from
# credits.txt: a line [Name] starts a page, which the main page lists as
# Name, at P2 for the first and on, and every line after it, to the next
# or the end, but blank lines at its end, is a text line of the page, a
# - entry, which Main draws as a space and the text, and never selects.
# Main scrolls a page only as its selection moves, and a page of text
# has one selectable line, Back, on the last row, so every line must be
# on the screen at once: the OSD has 16 rows while the menu is open
# (menu.cpp, OsdSetSize(16) as it opens), and Main writes a page's lines
# in rows 0 to OsdGetSize() - 2 and Back in the last, so a page holds
# CREDITS_LINES. The text has the row's 28 columns but the space,
# CREDITS_WIDTH, and none of a comma or semicolon, which end a CONF_STR
# field or entry, or a quote or backslash, which a Verilog string would
# take for its own. The main page draws a page's name before an arrow
# in the last column, so a name has one column fewer. Main's page number
# is one digit.

import re

import build

fpga = build.load_module(build.ROOT / "src/host/fpga/gen/version.py",
                         "fpga_version")

HOST_VERSION = 7
REG_VERSION = fpga.reg_version(fpga.MISTER, HOST_VERSION)
SS_BASE = 0x3E000000
SS_SLOT = 0x80000
SS_CONF = f"SS{SS_BASE:08X}:{SS_SLOT:X}"
DCON_BASE = 0x3F000000
DCON_MAX = 0x10000
if not (DCON_BASE >= SS_BASE + 4 * SS_SLOT and DCON_BASE % DCON_MAX == 0
        and DCON_BASE + DCON_MAX <= 0x40000000):
    raise SystemExit("version.py: the debug console's place in the DDR3 "
                     "must be aligned to its size, past the savestate "
                     "slots and in the DDR3's 1 GB")

TZ_DEF = "src/core/def/tz.def"
TZ_PAGE = "P1"
TZ_REGION_BITS = (10, 8)
TZ_CITY_BITS = (15, 11)
TZ_ENTRY_MAX = 2048
TZ_CONF_MAX = 10240
TZ_MASK_BITS = 16
TZ_NAME_MAX = 26

CREDITS = "src/host/mister/credits.txt"
CREDITS_FIRST_PAGE = 2
CREDITS_LINES = 15
CREDITS_WIDTH = 27


def bits_fit(bits, n, what):
    hi, lo = bits
    if hi - lo > 8:
        raise SystemExit(f"version.py: status[{hi}:{lo}] is wider than "
                         f"Main's 9 bits for an O entry")
    if n > 1 << (hi - lo + 1):
        raise SystemExit(f"version.py: {n} {what} do not fit "
                         f"status[{hi}:{lo}]")


def conf_name(n):
    if re.search(r'[,;"]', n):
        raise SystemExit(f"version.py: {n!r} cannot be a CONF_STR value")
    if len(n) > TZ_NAME_MAX:
        raise SystemExit(f"version.py: {n!r} is longer than the OSD "
                         f"shows whole, {TZ_NAME_MAX}")
    return n


def tz_regions():
    """[(region's name, its first zone's place in tz.def, its cities)],
    Etc/UTC first with no cities."""
    text = (build.ROOT / TZ_DEF).read_text(encoding="utf-8")
    names = re.findall(r'^X\("([^"]+)",\s*"[^"]*"\)', text, re.M)
    if not names or names[0] != "Etc/UTC":
        raise SystemExit(f"version.py: {TZ_DEF} must list Etc/UTC first")
    regions = [(conf_name(names[0]), 0, [])]
    for i, n in enumerate(names[1:], 1):
        region, _, city = n.partition("/")
        if not city:
            city = n
        if regions[-1][0] != region:
            if any(r[0] == region for r in regions):
                raise SystemExit(f"version.py: {TZ_DEF} must list "
                                 f"{region}'s zones together")
            regions.append((conf_name(region), i, []))
        regions[-1][2].append(conf_name(city))
    bits_fit(TZ_REGION_BITS, len(regions), "regions")
    for _, _, cities in regions:
        bits_fit(TZ_CITY_BITS, len(cities), "cities")
    if len(regions) > TZ_MASK_BITS:
        raise SystemExit(f"version.py: {len(regions) - 1} regions do not "
                         f"fit status_menumask bits 1 to "
                         f"{TZ_MASK_BITS - 1}")
    return regions


def o_bits(bits):
    return f"O[{bits[0]}:{bits[1]}]"


def hd_bit(n):
    """Main's name of status_menumask bit n in an H or h prefix."""
    return "0123456789ABCDEFGHIJKLMNOPQRSTUV"[n]


TZ_REGIONS = tz_regions()
TZ_ENTRIES = [f"{TZ_PAGE}{o_bits(TZ_REGION_BITS)},Region,"
              + ",".join(r[0] for r in TZ_REGIONS)]
TZ_ENTRIES += [f"h{hd_bit(n)}{TZ_PAGE}{o_bits(TZ_CITY_BITS)},City,"
               + ",".join(r[2]) for n, r in enumerate(TZ_REGIONS) if r[2]]
for e in TZ_ENTRIES:
    if len(e) >= TZ_ENTRY_MAX:
        raise SystemExit(f"version.py: {e[:40]}... is {len(e)} bytes, and "
                         f"Main holds {TZ_ENTRY_MAX - 1} an entry")
TZ_CONF = "".join(e + ";" for e in TZ_ENTRIES)


def credits_pages():
    """[(page's name, its lines)] from credits.txt."""
    pages = []
    text = (build.ROOT / CREDITS).read_text(encoding="ascii")
    for n, line in enumerate(text.splitlines(), 1):
        line = line.rstrip()
        where = f"version.py: {CREDITS}:{n}"
        m = re.fullmatch(r"\[([^\]]+)\]", line)
        if m:
            pages.append((m[1], []))
            line = m[1]
            if len(line) >= CREDITS_WIDTH:
                raise SystemExit(f"{where}: [{line}] is {len(line)} "
                                 f"columns, and the main page shows "
                                 f"{CREDITS_WIDTH - 1} before a page's "
                                 f"arrow")
        elif not pages:
            raise SystemExit(f"{where}: text before the first [page]")
        else:
            pages[-1][1].append(line)
        if re.search(r'[,;"\\]|[^ -~]', line):
            raise SystemExit(f"{where}: {line!r} has a character a "
                             f"CONF_STR text line cannot")
        if len(line) > CREDITS_WIDTH:
            raise SystemExit(f"{where}: {line!r} is {len(line)} columns, "
                             f"and the OSD shows {CREDITS_WIDTH}")
    for name, lines in pages:
        while lines and not lines[-1]:
            lines.pop()
        if not lines:
            raise SystemExit(f"version.py: {CREDITS}'s [{name}] is empty")
        if len(lines) > CREDITS_LINES:
            raise SystemExit(f"version.py: {CREDITS}'s [{name}] is "
                             f"{len(lines)} lines, and an OSD page shows "
                             f"{CREDITS_LINES} above its Back")
    if CREDITS_FIRST_PAGE + len(pages) - 1 > 9:
        raise SystemExit(f"version.py: {CREDITS}'s {len(pages)} pages "
                         f"go past Main's P9")
    return pages


CREDITS_PAGES = credits_pages()
CREDITS_ENTRIES = []
for i, (name, lines) in enumerate(CREDITS_PAGES):
    page = f"P{CREDITS_FIRST_PAGE + i}"
    CREDITS_ENTRIES += [f"{page},{name}"]
    CREDITS_ENTRIES += [f"{page}-,{x}" if x else f"{page}-" for x in lines]
CREDITS_CONF = "".join(e + ";" for e in CREDITS_ENTRIES)
if len(TZ_CONF) + len(CREDITS_CONF) >= TZ_CONF_MAX:
    raise SystemExit(f"version.py: the time zone's and the credits' "
                     f"entries are {len(TZ_CONF) + len(CREDITS_CONF)} "
                     f"bytes, and Main holds {TZ_CONF_MAX - 1} the whole "
                     f"CONF_STR")

NOTE = "Generated by src/host/mister/gen/version.py -- do not edit.\n"


def emit_h(path):
    with build.open_text(path) as f:
        f.write(f"/* {NOTE.strip()} */\n")
        f.write(f"#define MISTER_REG_VERSION {REG_VERSION:#x}\n")
        f.write(f"#define MISTER_SS_BASE {SS_BASE:#x}u\n")
        f.write(f"#define MISTER_SS_SLOT {SS_SLOT:#x}u\n")
        f.write(f"#define MISTER_DCON_BASE {DCON_BASE:#x}u\n")
        f.write(f"#define MISTER_DCON_MAX {DCON_MAX:#x}u\n")
        for name, bits in (("REGION", TZ_REGION_BITS), ("CITY", TZ_CITY_BITS)):
            f.write(f"#define MISTER_TZ_{name}_SHIFT {bits[1]}\n")
            f.write(f"#define MISTER_TZ_{name}_MASK "
                    f"{(1 << (bits[0] - bits[1] + 1)) - 1:#x}u\n")
        f.write(f"#define MISTER_TZ_REGIONS {len(TZ_REGIONS)}\n")
        f.write("#define MISTER_TZ_FIRSTS {"
                + ", ".join(str(r[1]) for r in TZ_REGIONS) + "}\n")
        f.write("#define MISTER_TZ_CITIES {"
                + ", ".join(str(max(len(r[2]), 1)) for r in TZ_REGIONS)
                + "}\n")

def emit_sv(path):
    with build.open_text(path) as f:
        f.write(f"// {NOTE}")
        # RP6502.sv, which is never verilated, is SS_CONF's, TZ_CONF's
        # and CREDITS_CONF's only user.
        f.write("package mister_version_pkg;\n")
        f.write("/* verilator lint_off UNUSEDPARAM */\n")
        f.write(f"localparam logic [31:0] REG_VERSION = 32'd{REG_VERSION};\n")
        f.write(f"localparam logic [31:0] SS_BASE = 32'h{SS_BASE:08X};\n")
        f.write(f"localparam logic [31:0] SS_SLOT = 32'h{SS_SLOT:08X};\n")
        f.write(f"localparam logic [31:0] DCON_BASE = 32'h{DCON_BASE:08X};\n")
        f.write(f"localparam logic [31:0] DCON_MAX = 32'h{DCON_MAX:08X};\n")
        f.write(f"localparam SS_CONF = \"{SS_CONF}\";\n")
        # A literal a value, as CONF_STRs are written, so no one string
        # nears what a Verilog tool need hold.
        parts = []
        for e in TZ_ENTRIES:
            fields = e.split(",")
            parts += [",".join(fields[:2]) + ","]
            parts += [v + "," for v in fields[2:-1]] + [fields[-1] + ";"]
        f.write("localparam TZ_CONF = {\n")
        f.write(",\n".join(f"    \"{x}\"" for x in parts))
        f.write("\n};\n")
        f.write("localparam CREDITS_CONF = {\n")
        f.write(",\n".join(f"    \"{e};\"" for e in CREDITS_ENTRIES))
        f.write("\n};\n")
        f.write("/* verilator lint_on UNUSEDPARAM */\n")
        f.write("endpackage\n")


if __name__ == "__main__":
    build.generate(inputs=["src/host/fpga/gen/version.py", TZ_DEF, CREDITS],
                   c={"mister_version.h": emit_h},
                   sv={"mister_version_pkg.sv": emit_sv})
