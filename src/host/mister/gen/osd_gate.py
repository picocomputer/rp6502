#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

"""The OSD's root page, RP6502.sv's CONF_STR as Main draws it, checked
whole. CONF_STR is joined from string literals, gen/version.py's
mister_version_pkg entries, gen/stamp.py's VERSION_CONF, taken at the full
width osd_text allows, and BUILD_DATE, taken at its six digits. The gate
draws the root page as Main's menu.cpp does (MENU_GENERIC_MAIN2) and
checks:

- the page opens with the machine's name, the version and the docs'
  address, each a text line, and a blank line after them;
- the page fits the menu's 16 rows less Main's Exit, so it never scrolls;
- every hand-written text line is one osd_text would make;
- the whole string, at its widest, fits Main's CONF_MAX.

Main starts at entry 2, after the core's name and the savestates' field.
An entry may carry H, D, h or d and a bit; the gate takes it as shown, the
widest the page can be. P<n><entry> is page n's and draws nothing on the
root page; P<n>,<name> is the page's link, a row. F, S, C, T, R, t, r, O,
o and - draw a row each; the rest, J, I, V and the like, none."""

import argparse
import re
from pathlib import Path

import build

ROWS = 16 - 1
BUILD_DATE = "000000"


def conf_str(top: str, v) -> str:
    m = re.search(r"localparam CONF_STR = \{(.*?)\};", top, re.S)
    if not m:
        raise SystemExit("osd_gate: RP6502.sv has no localparam CONF_STR")
    out = []
    token = re.compile(r'\s*(?:"((?:[^"\\]|\\.)*)"|(\w+)::(\w+)'
                       r'|`(\w+))\s*(?:,|$)')
    body = m.group(1).strip()
    pos = 0
    while pos < len(body):
        t = token.match(body, pos)
        if not t:
            raise SystemExit(f"osd_gate: CONF_STR has {body[pos:pos + 40]!r}"
                             ", which the gate cannot read")
        pos = t.end()
        lit, pkg, name, macro = t.groups()
        if lit is not None:
            out.append(lit)
        elif pkg == "mister_version_pkg" and isinstance(getattr(v, name, None),
                                                        str):
            out.append(getattr(v, name))
        elif (pkg, name) == ("mister_stamp_pkg", "VERSION_CONF"):
            out.append(v.osd_text("-" * v.OSD_TEXT_WIDTH, "the widest version"))
        elif macro == "BUILD_DATE":
            out.append(BUILD_DATE)
        else:
            raise SystemExit(f"osd_gate: CONF_STR has {t.group(0).strip()}, "
                             "which the gate does not know")
    return "".join(out)


def root_page(conf: str) -> list:
    """The root page's rows, each the entry that draws it."""
    rows = []
    for p in conf.split(";")[2:]:
        while p[:1] in ("H", "D", "h", "d") and len(p) > 2:
            p = p[2:]
        if p[:1] == "P" and p[2:3] != ",":
            continue
        if p[:1] in tuple("FSCTRtrOoP-"):
            rows.append(p)
    return rows


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True, help="gen/version.py")
    ap.add_argument("--top", required=True, help="tree/RP6502.sv")
    a = ap.parse_args()

    v = build.load_module(Path(a.version), "mister_version")
    conf = conf_str(Path(a.top).read_text(encoding="utf-8"), v)
    rows = root_page(conf)
    bad = []

    widest = v.osd_text("-" * v.OSD_TEXT_WIDTH, "the widest version")
    head = [v.TITLE_CONF[:-1], widest[:-1], v.DOCS_CONF[:-1], "-"]
    if rows[:4] != head:
        bad.append("the root page does not open with the machine's name, "
                   "the version, the docs' address and a blank line: "
                   f"{rows[:4]}")
    if len(rows) > ROWS:
        bad.append(f"the root page is {len(rows)} rows, and the OSD shows "
                   f"{ROWS} above Exit")
    for row in rows:
        if row.startswith("-,"):
            v.osd_text(row[2:], "a text line of the root page")
    if len(conf) >= v.CONF_MAX:
        bad.append(f"CONF_STR is up to {len(conf)} bytes, and Main holds "
                   f"{v.CONF_MAX - 1}")

    if bad:
        raise SystemExit("osd_gate: the OSD's root page is wrong\n"
                         + "\n".join(f"  {line}" for line in bad))
    print(f"OSD root page ok: {len(rows)} of {ROWS} rows, CONF_STR up to "
          f"{len(conf)} of {v.CONF_MAX - 1} bytes")
    for row in rows:
        print(f"  {row}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
