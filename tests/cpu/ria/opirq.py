#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROM of test_opirq (tests/lib/irq_rom.py)."""

from irq_rom import irq_rom
from rp6502_rom import main

CALLS = 300

ROMS = {"opirq": lambda: irq_rom(CALLS)}
main(globals())
