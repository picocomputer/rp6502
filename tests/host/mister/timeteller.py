#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROM of mister.osd_settings_reach_the_firmware: a program that keeps
asking the time, so the firmware has a ROM running while the OSD changes.
It writes the low word of each answer, UTC seconds since 1970, to XRAM at
AT_TIME."""

from rp6502_asm import (OP_TIME_GET, RW0_ADDR, RW0_DATA, RW0_STEP, XSTACK,
                        Asm)
from rp6502_rom import main

AT_TIME = 0xFE80


def timeteller():
    p = Asm()
    p.store(RW0_STEP, 1)
    p.symbol("again")
    p.store(RW0_ADDR, AT_TIME & 0xFF)
    p.store(RW0_ADDR + 1, AT_TIME >> 8)
    p.call(OP_TIME_GET)
    for i in range(8):
        p.lda_abs(XSTACK)
        if i < 4:
            p.sta_abs(RW0_DATA)
    p.jmp_abs("again")
    return p


ROMS = {"timeteller": timeteller}
main(globals())
