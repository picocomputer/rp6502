#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""The soft CPU's memory map that every FPGA host shares, checked against
every place that states it: sw/mmio.h's MEM_* sizes, the linker script
sw/link.ld, the cache's package mem_pkg.sv, and fpga_stage.sv, which puts
the soft CPU's memory at the start of the staging store. A host's own
layout above that memory is its own gate's, such as the Pocket's
stage_map_gate.py."""

import argparse
import re
from pathlib import Path


def defines(path: Path) -> dict:
    out = {}
    pat = re.compile(r"^#define\s+(\w+)\b(.*)$")
    num = re.compile(r"0[xX][0-9a-fA-F]+|\b\d+\b")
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
    ap.add_argument("--mmio", required=True, help="sw/mmio.h")
    ap.add_argument("--mem", required=True, help="mem_pkg.sv")
    ap.add_argument("--link", required=True, help="sw/link.ld")
    ap.add_argument("--stage", required=True, help="fpga_stage.sv")
    a = ap.parse_args()

    mm = defines(Path(a.mmio))
    bad = []

    def want(what, got, expect):
        if got != expect:
            bad.append(f"{what}: {got:#010x} is not {expect:#010x}")

    for name in ("MEM_MAX", "MEM_ROM_MAX", "MEM_RAM", "MEM_RAM_MAX"):
        if name not in mm:
            raise SystemExit(f"mem_map_gate: mmio.h has no {name}")

    # The cache's window is a power of two at the start of the staging
    # store, with the ROM block at its start, the RAM block after it, and
    # nothing else in it.
    want("RAM block base", mm["MEM_RAM"], mm["MEM_ROM_MAX"])
    if mm["MEM_RAM"] + mm["MEM_RAM_MAX"] > mm["MEM_MAX"]:
        bad.append("the RAM block runs off the cache's window")
    if mm["MEM_MAX"] & (mm["MEM_MAX"] - 1):
        bad.append("the cache's window is not a power of two")

    pkg = dict(re.findall(r"localparam int (\w+) = (\d+);",
                          Path(a.mem).read_text(encoding="utf-8")))
    for name, size in (("MEM_WORDS", "MEM_MAX"),
                       ("ROM_WORDS", "MEM_ROM_MAX")):
        if name not in pkg:
            bad.append(f"the memory package has no {name}")
        else:
            want(f"package {name}", int(pkg[name]) * 4, mm[size])

    link = Path(a.link).read_text(encoding="utf-8")
    for name, flags, base, size in (("ROM", "rx", 0, "MEM_ROM_MAX"),
                                    ("RAM", "rw", mm["MEM_RAM"],
                                     "MEM_RAM_MAX")):
        m = re.search(rf"{name} \({flags}\) : ORIGIN = (0x[0-9A-Fa-f]+), "
                      r"LENGTH = (\d+)K", link)
        if not m:
            bad.append(f"link.ld has no {name} region")
        else:
            want(f"linked {name} base", int(m.group(1), 16), base)
            want(f"linked {name} size", int(m.group(2)) * 1024, mm[size])

    # The soft CPU's memory is at staging address 0, so the cache's line
    # address goes to the SDRAM zero-extended.
    stage = Path(a.stage).read_text(encoding="utf-8")
    if not re.search(r"fpga_stage_line_addr = \{\{\(AW-1-MEM_AW\)"
                     r"\{1'b0\}\}, line_addr\};", stage):
        bad.append("fpga_stage does not zero-extend the cache's line "
                   "address")

    if bad:
        raise SystemExit("mem_map_gate: the soft CPU's memory map disagrees\n"
                         + "\n".join(f"  {line}" for line in bad))
    print(f"memory map ok: ROM block {mm['MEM_ROM_MAX'] // 1024} KB, "
          f"RAM block {mm['MEM_RAM_MAX'] // 1024} KB, "
          f"window {mm['MEM_MAX'] // 1024} KB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
