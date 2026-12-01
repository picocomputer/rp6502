#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The fitter can duplicate a register, and the Design Assistant report can
# list the copy, named with a ~DUPLICATE suffix, as a separate structure,
# so pocket_file_id[7] and pocket_file_id[7]~DUPLICATE appear as two Rule
# D101 structures for one clock-domain crossing.
#
# A finding whose first row names a node is about that node, and the
# report can list it twice, once for the register and once for its copy,
# with the source rows only under one of them: Rule S104 names
# pll_hdmi_adj|i_delay[9] with its source, cfg_done, and
# i_delay[9]~DUPLICATE alone. Such a finding is counted by its folded
# first node. A Structure finding has no first node and is counted by
# the folded set of all its nodes.
#
# A baseline line "core PREFIX" names the hierarchy the project controls,
# such as emu:emu| in a MiSTer core, whose framework around it is vendored
# and never edited. A finding is then the core's when one of its nodes,
# from any of its rows, starts with PREFIX, and only the core's findings
# count against the baseline. The rest are the framework's alone; their
# count can move between fits of the same design, so the gate prints it
# for each rule and never fails on it. Without a core line, every finding
# counts.

import re
import sys
from collections import defaultdict
from pathlib import Path

# T101 and T102 are information-only rules that list nodes with high
# fan-out, so their findings are not defects.
IGNORED = ("T101", "T102")

# In the report, a finding's first row names the rule and may hold a node
# in its second cell. The finding's other nodes follow on rows indented two
# spaces, one node in the second cell of each. The table of enabled rules
# uses the same first row with "On" in the second cell.
RULE_ROW = re.compile(r"^;\s*Rule\s+(\w+):\s*(.*?)\s*;\s*([^;]*?)\s*;")
NODE_ROW = re.compile(r"^;\s{2,}[^;]*;\s*([^;]*?)\s*;")


def parse_summary(text: str) -> dict[str, int]:
    found: dict[str, int] = {}
    for rule, count in re.findall(
            r"^;\s*-\s*Rule\s+(\w+)\s*;\s*(\d+)\s*;", text, re.M):
        if rule not in IGNORED:
            found[rule] = int(count)
    return found


def fold(node: str) -> str:
    return node.replace("~DUPLICATE", "")


# Each rule's findings, from the key a finding is counted by to the nodes
# of every row listed under that key.
def parse_findings(text: str) -> dict[str, dict[frozenset[str], set[str]]]:
    findings: dict[str, dict[frozenset[str], set[str]]] = defaultdict(dict)
    rule = None
    head = None
    names: set[str] | None = None

    def close() -> None:
        if rule and names is not None:
            key = frozenset({head} if head else names)
            findings[rule].setdefault(key, set()).update(names)

    for line in text.splitlines():
        m = RULE_ROW.match(line)
        if m:
            close()
            rule, desc, node = m.groups()
            if node == "On" or (not node and "- Structure" not in desc):
                rule, names = None, None
                continue
            head = fold(node) if node else None
            names = {head} if head else set()
            continue
        m = NODE_ROW.match(line)
        if m and names is not None:
            if m.group(1):
                names.add(fold(m.group(1)))
            continue
        close()
        rule, names = None, None
    close()
    return {r: s for r, s in findings.items() if r not in IGNORED}


def parse_baseline(text: str) -> tuple[dict[str, int], str | None]:
    allowed: dict[str, int] = {}
    core = None
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        key, value = line.split()
        if key == "core":
            core = value
        else:
            allowed[key] = int(value)
    return allowed, core


def is_core(nodes: set[str], core: str | None) -> bool:
    return core is None or any(n.startswith(core) for n in nodes)


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: drc_gate.py <project.drc.rpt> <baseline>",
              file=sys.stderr)
        return 2
    report, baseline = Path(sys.argv[1]), Path(sys.argv[2])
    if not report.exists():
        print(f"drc_gate: {report} missing — did quartus_drc run?",
              file=sys.stderr)
        return 1
    text = report.read_text(errors="replace")
    if "Design Assistant Summary" not in text:
        print("drc_gate: no Design Assistant Summary; the report is not a"
              " rule check or its format moved", file=sys.stderr)
        return 1

    structures = parse_summary(text)
    allowed, core = (parse_baseline(baseline.read_text())
                     if baseline.exists() else ({}, None))
    findings = parse_findings(text)
    named = {r: sum(is_core(n, core) for n in f.values())
             for r, f in findings.items()}
    vendor = {r: len(f) - named[r] for r, f in findings.items()}
    found = {r: named.get(r, n) for r, n in structures.items()}

    grew = [(r, n, allowed.get(r, 0)) for r, n in sorted(found.items())
            if n > allowed.get(r, 0)]
    shrank = [(r, n, allowed[r]) for r, n in sorted(found.items())
              if r in allowed and n < allowed[r]]
    gone = sorted(set(allowed) - set(found))

    for rule, n in sorted(found.items()):
        was = allowed.get(rule)
        mark = "  NEW" if n > (was or 0) else ""
        print(f"  Rule {rule:<5} {n:5d}   structures {structures[rule]:5d}"
              + (f"   vendor {vendor.get(rule, 0):5d}" if core else "")
              + (f"   baseline {was}" if was is not None else "")
              + mark)
    if core:
        print(f"\n  vendor: findings with no node in {core},"
              " reported and not gated")

    for rule, n, was in shrank:
        print(f"drc_gate: Rule {rule} fell {was} -> {n} —"
              " lower the baseline", file=sys.stderr)
    for rule in gone:
        print(f"drc_gate: Rule {rule} no longer fires — drop it from the"
              " baseline", file=sys.stderr)

    if grew:
        print("\ndrc_gate: " + ", ".join(
            f"Rule {r} {was} -> {n}" for r, n, was in grew)
            + " — a new violation entered the design", file=sys.stderr)
        return 1
    print("\ndrc_gate: no new violations")
    return 0


if __name__ == "__main__":
    sys.exit(main())
