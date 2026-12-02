#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""The MiSTer's map of the DDR3, gen/version.py's DDR_MAP, checked against
every place that depends on it. version.py checks the map itself when it
loads: its regions are in the DDR3 the core keeps to, on 4 KB boundaries,
apart, with the debug console's block aligned to its size and the ROM slot
at the top. This gate checks the rest:

- The soft CPU's block holds its memory, sw/mmio.h's MEM_MAX bytes, which
  is the cache's window, and the savestate blob past it, sw/bridge.h's
  SST_BLOB, of a slot's bytes less its header.
- Nothing the ARM writes, the savestate slots, the debug console's block
  and the ROM slot, shares a byte with the cache's window or the blob. So
  the cache never holds a line that Main or a tool on Linux has changed.
- RP6502.sv gives Main the savestate slots from mister_version_pkg's
  SS_CONF, and Load ROM's address, the ROM slot, from its SLOT_CONF.
- mister_mem puts the soft CPU's memory and the staging store at the soft
  CPU's block, mister_version_pkg's MEM_BASE: the cache's line n at
  MEM_BASE + n times its bytes, and the store's byte n at MEM_BASE + n.
- sw/bridge.h places the ROM slot and the savestate slots in the staging
  store from mister_version.h, at their distance from MEM_BASE.
- The firmware reaches the debug console's block only through the host
  window's window 6, never at its place in the DDR3, where a read could
  be served from a copy the tool on Linux has since written past."""

import argparse
import re
from pathlib import Path

import build


def defines(path: Path) -> dict:
    out = {}
    pat = re.compile(r"^#define\s+(\w+)\b(.*)$")
    num = re.compile(r"0[xX][0-9a-fA-F]+|\b\d+(?=[uU]?\b)")
    for line in path.read_text(encoding="utf-8").splitlines():
        m = pat.match(line)
        if not m:
            continue
        found = num.findall(m.group(2))
        if len(found) == 1:
            out[m.group(1)] = int(found[0], 0)
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True, help="gen/version.py")
    ap.add_argument("--mmio", required=True, help="host/fpga/sw/mmio.h")
    ap.add_argument("--top", required=True, help="tree/RP6502.sv")
    ap.add_argument("--mem", required=True, help="core/mister_mem.sv")
    ap.add_argument("--sw", required=True, help="the MiSTer's sw/")
    a = ap.parse_args()

    v = build.load_module(Path(a.version), "mister_version")
    mm = defines(Path(a.mmio))
    if "MEM_MAX" not in mm:
        raise SystemExit("mister_map_gate: mmio.h has no MEM_MAX")
    bad = []

    cached = (v.MEM_BASE, mm["MEM_MAX"] + v.SS_SLOT - 8)
    if cached[1] > v.MEM_BLOCK:
        bad.append(f"the soft CPU's memory and the savestate blob, "
                   f"{cached[1]:#x} bytes, are past its block's "
                   f"{v.MEM_BLOCK:#x}")
    for name, base, size in v.DDR_MAP:
        if base == v.MEM_BASE:
            continue
        if base < cached[0] + cached[1] and cached[0] < base + size:
            bad.append(f"{name}, which the ARM writes, shares bytes with "
                       f"the soft CPU's memory or the savestate blob")

    top = Path(a.top).read_text(encoding="utf-8")
    if not re.search(r'"RP6502;",\s*mister_version_pkg::SS_CONF,\s*";"',
                     top):
        bad.append("RP6502.sv's CONF_STR does not give Main the savestate "
                   "slots from mister_version_pkg's SS_CONF")
    if not re.search(r'"FS1,RP\*,Load ROM,",\s*mister_version_pkg::SLOT_CONF,'
                     r'\s*";"', top):
        bad.append("RP6502.sv's CONF_STR does not give Load ROM the ROM "
                   "slot's address from mister_version_pkg's SLOT_CONF")

    mem = Path(a.mem).read_text(encoding="utf-8")
    for what, line in (
            ("its base", r"MEM_WORD = 29'\(MEM_BASE >> 3\);"),
            ("the cache's lines",
             r"mister_mem_addr = MEM_WORD \+ 29'\(\{line_addr, "
             r"BEAT_AB'\(1'b0\)\}\);"),
            ("the staging store's writes",
             r"mister_mem_addr = MEM_WORD \+ 29'\(stage_addr\[27:3\]\);"),
            ("the staging store's reads",
             r"mister_mem_addr = MEM_WORD\s+\+ 29'\(\{stage_addr"
             r"\[27:LINE_AB\], BEAT_AB'\(1'b0\)\}\);")):
        if not re.search(line, mem):
            bad.append(f"mister_mem does not put {what} at "
                       f"mister_version_pkg's MEM_BASE")

    bridge = Path(a.sw, "bridge.h").read_text(encoding="utf-8")
    for name, value in (
            ("ROM_BRIDGE", r"\(MISTER_SLOT_BASE - MISTER_MEM_BASE\)"),
            ("ROM_MAX", r"MISTER_SLOT_MAX"),
            ("SST_SLOT_BRIDGE", r"\(MISTER_SS_BASE - MISTER_MEM_BASE\)")):
        if not re.search(rf"^#define {name} {value}$", bridge, re.M):
            bad.append(f"sw/bridge.h's {name} is not {value.replace(chr(92), '')}"
                       f" from mister_version.h")

    for src in sorted(Path(a.sw).glob("*.[ch]")):
        if re.search(r"\bMISTER_DCON_BASE\b",
                     src.read_text(encoding="utf-8")):
            bad.append(f"{src.name} names the debug console's place in the "
                       "DDR3; the firmware reaches it through window 6")

    if bad:
        raise SystemExit("mister_map_gate: the DDR3's map disagrees\n"
                         + "\n".join(f"  {line}" for line in bad))
    print("DDR3 map ok: "
          + ", ".join(f"{name} at {base:#010x}" for name, base, _
                      in v.DDR_MAP))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
