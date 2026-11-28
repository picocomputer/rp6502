#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

import argparse
import json
import re
from pathlib import Path

# This is STAGE in host/fpga/sw/mmio.h, the soft CPU's address for bridge
# address 0 of the staging store.
STAGE_BASE = 0x60000000

FILE_SLOT_FIRST = 1
FILE_SLOT_COUNT = 8

FIRMWARE_FILE = "firmware.bin"

# The Pocket's SDRAM is 64 MB. Its bottom 2 MB holds, in this order: the
# soft CPU's memory at 0, which is the cache's window and holds its ROM and
# RAM blocks with room for them to grow, then the file windows, the Get
# File scratch and last the savestate window. A load writes the savestate
# at the window's start with nothing around it (measured on a Pocket). The
# ROM slot is everything above, 62 MB, a limit of the system: a whole ROM
# has to load into it, so nothing takes from it. A hot reload writes
# through the first data.json record, so the ROM is that record, slot 0.
SDRAM_BYTES = 0x04000000
LOW_BYTES = 0x00200000
ROM_SLOT_BYTES = SDRAM_BYTES - LOW_BYTES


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


def slots(path: Path) -> list:
    doc = json.loads(path.read_text(encoding="utf-8"))
    return doc["data"]["data_slots"]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("--mmio", action="append", required=True,
                    help="a firmware header of defines; give each one")
    ap.add_argument("--bench")
    ap.add_argument("--mem", help="package holding the soft CPU's memory")
    ap.add_argument("--sst")
    ap.add_argument("--top")
    ap.add_argument("--core")
    ap.add_argument("--stage", help="fpga_stage.sv")
    ap.add_argument("--bridge")
    ap.add_argument("--link")
    ap.add_argument("--version", help="gen/version.py")
    a = ap.parse_args()

    records = slots(Path(a.data))
    ds = {int(s["id"]): s for s in records}
    bad = []
    mm = {}
    for path in a.mmio:
        for name, value in defines(Path(path)).items():
            if name in mm:
                bad.append(f"{name} is defined in more than one --mmio header")
            mm[name] = value

    def want(what, got, expect):
        if got != expect:
            bad.append(f"{what}: {got:#010x} is not {expect:#010x}")

    def addr(slot_id):
        return int(ds[slot_id]["address"], 0)

    if int(records[0]["id"]) != 0:
        bad.append("the ROM, slot 0, is not the first data.json record")
    want("slot 0 address", addr(0), LOW_BYTES)
    want("slot 0 size_maximum", int(ds[0]["size_maximum"], 0),
         ROM_SLOT_BYTES)
    want("ROM base", mm["ROM_BRIDGE"], addr(0))
    want("ROM ceiling", mm["ROM_MAX"], ROM_SLOT_BYTES)
    want("ROM slot's end", mm["ROM_BRIDGE"] + mm["ROM_MAX"], SDRAM_BYTES)

    # The bottom 2 MB, in order. The soft CPU's memory is first, MEM_MAX
    # bytes at MEM_BRIDGE, 0: the cache's window, a power of two at a
    # multiple of its size, with the ROM block at its start, the RAM block
    # after it, and nothing else in it.
    want("memory base", mm["MEM_BRIDGE"], 0)
    want("RAM block base", mm["MEM_RAM"], mm["MEM_ROM_MAX"])
    if mm["MEM_RAM"] + mm["MEM_RAM_MAX"] > mm["MEM_MAX"]:
        bad.append("the RAM block runs off the cache's window")
    if mm["MEM_MAX"] & (mm["MEM_MAX"] - 1) or \
            mm["MEM_BRIDGE"] % mm["MEM_MAX"]:
        bad.append("the cache's window is not a power of two at a "
                   "multiple of its size")
    fw = [i for i, s in ds.items() if s.get("filename") == FIRMWARE_FILE]
    if len(fw) != 1:
        bad.append(f"data.json has {len(fw)} {FIRMWARE_FILE} slots")
    else:
        s = ds[fw[0]]
        want("firmware slot address", addr(fw[0]), mm["MEM_BRIDGE"])
        want("firmware slot size_maximum",
             int(s.get("size_maximum", "0"), 0), mm["MEM_ROM_MAX"])
        if not s.get("required") or s.get("deferload"):
            bad.append("the firmware slot is not loaded before the core "
                       "leaves reset")
    want("first file window", addr(FILE_SLOT_FIRST),
         mm["MEM_BRIDGE"] + mm["MEM_MAX"])
    want("first file window in the staging store",
         mm["SLOT_WIN_BASE"], STAGE_BASE + mm["SLOT_WIN_BRIDGE"])
    want("first file window's bridge address",
         mm["SLOT_WIN_BRIDGE"], addr(FILE_SLOT_FIRST))
    files_end = addr(FILE_SLOT_FIRST) + FILE_SLOT_COUNT * mm["SLOT_WIN_SIZE"]
    want("Get File scratch", mm["GETFILE_BRIDGE"], files_end)
    want("savestate window", mm["SST_BLOB_BRIDGE"],
         mm["GETFILE_BRIDGE"] + mm["GETFILE_MAX"])
    want("savestate window's end",
         mm["SST_BLOB_BRIDGE"] + mm["SST_BLOB_MAX"], mm["ROM_BRIDGE"])
    want("savestate window in the staging store",
         mm["SST_BLOB"], STAGE_BASE + mm["SST_BLOB_BRIDGE"])

    for d in range(FILE_SLOT_COUNT):
        base = addr(FILE_SLOT_FIRST) + d * mm["SLOT_WIN_SIZE"]
        want(f"file slot {FILE_SLOT_FIRST + d} address",
             addr(FILE_SLOT_FIRST + d), base)

    # The ROM, the file slots and the firmware are every slot there is.
    known = {0, *range(FILE_SLOT_FIRST, FILE_SLOT_FIRST + FILE_SLOT_COUNT),
             *fw}
    for slot_id in sorted(set(ds) - known):
        bad.append(f"slot {slot_id} ({ds[slot_id]['name']}) is not the ROM, "
                   "a file slot or the firmware")

    want("Get File scratch window",
         mm["GETFILE_WIN"], STAGE_BASE + mm["GETFILE_BRIDGE"])

    # Every region of the SDRAM, each slot at the most it can hold. No two
    # may share a byte and none may run off the chip.
    regions = [("the savestate blob window", mm["SST_BLOB_BRIDGE"],
                mm["SST_BLOB_MAX"]),
               ("the Get File scratch", mm["GETFILE_BRIDGE"],
                mm["GETFILE_MAX"]),
               ("the ROM block", mm["MEM_BRIDGE"], mm["MEM_ROM_MAX"]),
               ("the RAM block", mm["MEM_BRIDGE"] + mm["MEM_RAM"],
                mm["MEM_RAM_MAX"])]
    for slot_id, s in ds.items():
        if s.get("filename") == FIRMWARE_FILE:
            continue
        if "size_exact" in s:
            span = int(s["size_exact"], 0)
        elif "size_maximum" in s:
            span = int(s["size_maximum"], 0)
        elif FILE_SLOT_FIRST <= slot_id < FILE_SLOT_FIRST + FILE_SLOT_COUNT:
            span = mm["SLOT_WIN_SIZE"]
        else:
            bad.append(f"slot {slot_id} states no size")
            continue
        regions.append((f"slot {slot_id}", addr(slot_id), span))
    regions.sort(key=lambda r: r[1])
    for (lo, lo_at, lo_span), (hi, hi_at, _) in zip(regions, regions[1:]):
        if lo_at + lo_span > hi_at:
            bad.append(f"{lo} runs {lo_at + lo_span:#010x} into {hi} at "
                       f"{hi_at:#010x}")
    last, last_at, last_span = regions[-1]
    if last_at + last_span > SDRAM_BYTES:
        bad.append(f"{last} runs {last_at + last_span:#010x} off the SDRAM")

    if a.bench:
        tb = defines(Path(a.bench))
        want("bench ROM base", tb["TB_STAGE_ROM_BASE"], mm["ROM_BRIDGE"])
        want("bench memory base", tb["TB_STAGE_MEM_BASE"], mm["MEM_BRIDGE"])
        want("bench memory size", tb["TB_STAGE_MEM_SIZE"], mm["MEM_MAX"])
        want("bench ROM block size",
             tb["TB_STAGE_MEM_ROM_SIZE"], mm["MEM_ROM_MAX"])
        want("bench RAM block size",
             tb["TB_STAGE_MEM_RAM_SIZE"], mm["MEM_RAM_MAX"])
        want("bench window base",
             tb["TB_STAGE_WIN_BASE"], addr(FILE_SLOT_FIRST))
        want("bench window size",
             tb["TB_STAGE_WIN_SIZE"], mm["SLOT_WIN_SIZE"])

    def sv_hex(path, pattern, what):
        m = re.search(pattern + r" = 32'h([0-9A-Fa-f_]+)",
                      Path(path).read_text(encoding="utf-8"))
        if not m:
            bad.append(f"{what} is not stated")
            return None
        return int(m.group(1).replace("_", ""), 16)

    def want_sv(path, pattern, what, expect):
        got = sv_hex(path, pattern, what)
        if got is not None:
            want(what, got, expect)

    if a.core:
        want_sv(a.core, r"localparam logic \[31:0\] SST_BASE",
                "pocket_core savestate window", mm["SST_BLOB_BRIDGE"])
        want_sv(a.core, r"localparam logic \[31:0\] SST_WINDOW",
                "pocket_core savestate window size", mm["SST_BLOB_MAX"])
        core = Path(a.core).read_text(encoding="utf-8")
        if not re.search(r"\.BLOB_BASE\(SST_BASE\),\s*"
                         r"\.BLOB_WINDOW\(SST_WINDOW\)", core):
            bad.append("pocket_core does not give pocket_sst its window")
        want_sv(a.core, r"localparam logic \[31:0\] MEM_BYTES",
                "pocket_core's ROM and RAM blocks",
                mm["MEM_RAM"] + mm["MEM_RAM_MAX"])
        if not re.search(r"pocket_bridge #\(\s*\.MEM_BYTES\(MEM_BYTES\)\s*\)",
                         core):
            bad.append("pocket_core does not give pocket_bridge the ROM "
                       "and RAM blocks")
        # fpga_stage and fpga_sdram are given the SDRAM's size: AW word
        # address bits, which are 15 + COL_W.
        m = re.search(r"fpga_stage #\(\s*\.AW\((\d+)\)\s*\)", core)
        if not m:
            bad.append("pocket_core gives fpga_stage no AW")
        else:
            want("fpga_stage's SDRAM", 2 << int(m.group(1)), SDRAM_BYTES)
        m = re.search(r"fpga_sdram #\([^;]*?\.COL_W\((\d+)\)", core)
        if not m:
            bad.append("pocket_core gives fpga_sdram no COL_W")
        else:
            want("fpga_sdram's SDRAM", 2 << (15 + int(m.group(1))),
                 SDRAM_BYTES)
    # The soft CPU's memory is at SDRAM 0, so the cache's line address
    # goes to the SDRAM zero-extended.
    if a.stage:
        stage = Path(a.stage).read_text(encoding="utf-8")
        if not re.search(r"fpga_stage_line_addr = \{\{\(AW-1-MEM_AW\)"
                         r"\{1'b0\}\}, line_addr\};", stage):
            bad.append("fpga_stage does not zero-extend the cache's line "
                       "address")
    if a.bridge:
        want_sv(a.bridge, r"parameter logic \[31:0\] MEM_BYTES",
                "pocket_bridge's ROM and RAM blocks",
                mm["MEM_RAM"] + mm["MEM_RAM_MAX"])
    pkg = {}
    if a.mem:
        pkg = dict(re.findall(r"localparam int (\w+) = (\d+);",
                              Path(a.mem).read_text(encoding="utf-8")))
        for name, size in (("MEM_WORDS", "MEM_MAX"),
                           ("ROM_WORDS", "MEM_ROM_MAX")):
            if name not in pkg:
                bad.append(f"the memory package has no {name}")
            else:
                want(f"package {name}", int(pkg[name]) * 4, mm[size])
    if a.link:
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

    # pocket_sst's defaults are the window tb_psst.sv tests.
    if a.sst:
        want_sv(a.sst, r"parameter logic \[31:0\] BLOB_BASE",
                "pocket_sst's default blob address", mm["SST_BLOB_BRIDGE"])
        want_sv(a.sst, r"parameter logic \[31:0\] BLOB_WINDOW",
                "pocket_sst's default blob window", mm["SST_BLOB_MAX"])
    sst_bytes = None
    if a.version:
        m = re.search(r"^SST_BYTES = (0[xX][0-9A-Fa-f]+|\d+)$",
                      Path(a.version).read_text(encoding="utf-8"), re.M)
        if not m:
            bad.append("version.py has no SST_BYTES")
        else:
            sst_bytes = int(m.group(1), 0)
            if sst_bytes > mm["SST_BLOB_MAX"]:
                bad.append(f"savestate {sst_bytes:#x} is over the "
                           f"window's {mm['SST_BLOB_MAX']:#x}")
    if a.top:
        src = Path(a.top).read_text(encoding="utf-8")
        if not re.search(r"savestate_size = pocket_version_pkg::SST_BYTES;",
                         src):
            bad.append("core_top's savestate size is not SST_BYTES")
        m = re.search(r"savestate_maxloadsize = 32'd(\d+)", src)
        if not m:
            bad.append("core_top has no savestate load size")
        else:
            want("host max load size", int(m.group(1)), mm["SST_BLOB_MAX"])
        want_sv(a.top, "savestate_addr", "host blob address",
                mm["SST_BLOB_BRIDGE"])
        # core_top's bridge read decode routes the savestate window's
        # reads to pocket_core. Its first pattern must cover the window.
        m = re.search(r"casex\(bridge_addr\)\s*default:.*?end\s*"
                      r"32'b([01x_]{39}):\s*begin\s*"
                      r"bridge_rd_data <= file_bridge_rd_data;", src, re.S)
        if not m:
            bad.append("core_top has no read decode for the savestate "
                       "window")
        else:
            pat = m.group(1).replace("_", "")
            care = int(pat.replace("0", "1").replace("x", "0"), 2)
            value = int(pat.replace("x", "0"), 2)
            lo = mm["SST_BLOB_BRIDGE"]
            hi = lo + mm["SST_BLOB_MAX"] - 1
            if lo & care != value or hi & care != value:
                bad.append(f"core_top's read decode {m.group(1)} does not "
                           "cover the savestate window")

    if bad:
        raise SystemExit("stage_map_gate: the staging map disagrees\n"
                         + "\n".join(f"  {line}" for line in bad))

    blob = f", state {sst_bytes // 1024} KB" if sst_bytes else ""
    print(f"stage map ok: {len(ds)} slots, ROM ceiling {mm['ROM_MAX']:#010x}, "
          f"ROM block {mm['MEM_ROM_MAX'] // 1024} KB, "
          f"RAM block {mm['MEM_RAM_MAX'] // 1024} KB, "
          f"blob {mm['SST_BLOB_MAX'] // 1024} KB at "
          f"{mm['SST_BLOB_BRIDGE']:#010x}{blob}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
