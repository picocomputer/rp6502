#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

import argparse
import json
import re
from pathlib import Path

# The Pocket's layout of its SDRAM above the soft CPU's memory, checked
# against data.json, sw/bridge.h, the bench and the Pocket's RTL. The soft
# CPU's memory itself, which every FPGA host shares, is
# host/fpga/gen/mem_map_gate.py's; where it sits in the SDRAM is this
# gate's. The firmware reaches each region at
# mmio.h's STAGE plus its bridge address, as sw/bridge.h defines them.

FIRMWARE_FILE = "boot.bin"

# The Pocket's SDRAM is 64 MB. Its bottom 2 MB holds, in this order: the
# soft CPU's memory at 0, which is the cache's window and holds its ROM and
# RAM blocks with room for them to grow, then the windows of the two File
# slots, sw/bridge.h's SLOT_SAV and SLOT_DEBUG, the Get File scratch and
# last the savestate window. A load writes the savestate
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
    num = re.compile(r"0[xX][0-9a-fA-F]+|\b\d+(?=[uU]?\b)")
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
    ap.add_argument("--sst")
    ap.add_argument("--top")
    ap.add_argument("--core")
    ap.add_argument("--bridge")
    ap.add_argument("--stage", help="pocket_stage.sv")
    ap.add_argument("--sdram", help="pocket_sdram.sv")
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
    # bytes at MEM_BRIDGE, 0, as on every FPGA host.
    want("memory base", mm["MEM_BRIDGE"], 0)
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
    # The two File slots, plain deferload slots, the .sav's first and
    # the debug link's after it, each with its window.
    file_slots = [mm["SLOT_SAV"], mm["SLOT_DEBUG"]]
    if file_slots != [file_slots[0], file_slots[0] + 1]:
        bad.append("SLOT_DEBUG does not follow SLOT_SAV")
    for slot_id in file_slots:
        if slot_id not in ds:
            bad.append(f"data.json has no slot {slot_id}")
            continue
        s = ds[slot_id]
        if s.get("required") or not s.get("deferload") or "filename" in s:
            bad.append(f"slot {slot_id} ({s['name']}) is not a plain "
                       "deferload slot")
    if any(slot_id not in ds for slot_id in file_slots):
        raise SystemExit("stage_map_gate: the staging map disagrees\n"
                         + "\n".join(f"  {line}" for line in bad))
    want("first file window", addr(file_slots[0]),
         mm["MEM_BRIDGE"] + mm["MEM_MAX"])
    want("first file window's bridge address",
         mm["SLOT_WIN_BRIDGE"], addr(file_slots[0]))
    files_end = addr(file_slots[0]) + len(file_slots) * mm["SLOT_WIN_SIZE"]
    want("Get File scratch", mm["GETFILE_BRIDGE"], files_end)
    want("savestate window", mm["SST_BLOB_BRIDGE"],
         mm["GETFILE_BRIDGE"] + mm["GETFILE_MAX"])
    want("savestate window's end",
         mm["SST_BLOB_BRIDGE"] + mm["SST_BLOB_MAX"], mm["ROM_BRIDGE"])

    for d, slot_id in enumerate(file_slots):
        base = addr(file_slots[0]) + d * mm["SLOT_WIN_SIZE"]
        want(f"file slot {slot_id} address", addr(slot_id), base)

    # The ROM, the two File slots and the firmware are every slot there is.
    known = {0, *file_slots, *fw}
    for slot_id in sorted(set(ds) - known):
        bad.append(f"slot {slot_id} ({ds[slot_id]['name']}) is not the ROM, "
                   "a file slot or the firmware")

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
        elif slot_id in file_slots:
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
             tb["TB_STAGE_WIN_BASE"], addr(file_slots[0]))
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
        # pocket_stage is given the SDRAM's size, AW word address bits.
        m = re.search(r"pocket_stage #\(\s*\.AW\((\d+)\)\s*\)", core)
        if not m:
            bad.append("pocket_core gives pocket_stage no AW")
        else:
            want("pocket_stage's SDRAM", 2 << int(m.group(1)), SDRAM_BYTES)
    if a.sdram:
        m = re.search(r"localparam int AW = (\d+);",
                      Path(a.sdram).read_text(encoding="utf-8"))
        if not m:
            bad.append("pocket_sdram states no AW")
        else:
            want("pocket_sdram's SDRAM", 2 << int(m.group(1)), SDRAM_BYTES)
    # The soft CPU's memory is at staging address 0, MEM_BRIDGE, so the
    # cache's line address goes to the SDRAM zero-extended.
    if a.stage:
        stage = Path(a.stage).read_text(encoding="utf-8")
        if not re.search(r"pocket_stage_line_addr = \{\{\(AW-1-MEM_AW\)"
                         r"\{1'b0\}\}, line_addr\};", stage):
            bad.append("pocket_stage does not zero-extend the cache's line "
                       "address")
    if a.bridge:
        want_sv(a.bridge, r"parameter logic \[31:0\] MEM_BYTES",
                "pocket_bridge's ROM and RAM blocks",
                mm["MEM_RAM"] + mm["MEM_RAM_MAX"])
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
