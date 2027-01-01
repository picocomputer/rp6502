#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Runs with the same seeds have the same status, though the program reads files
as it starts, because with no window a file transfer completes before the call
returns."""

import sys
from pathlib import Path

import rp6502

ADVENTURE = str(Path(__file__).resolve().parents[2] / "roms" / "adventure.rp6502")


def test_repeat():
    answers = []
    for _ in range(3):
        with rp6502.Emu("--memseed", "1", ADVENTURE) as e:
            answers.append(e("""
                .status.seed = 1
                run 20
                .status
                """))
    assert answers[0] == answers[1] == answers[2], f"the runs differ: {answers}"


TESTS = {"repeat": test_repeat}
TESTS[sys.argv.pop(1)]()
