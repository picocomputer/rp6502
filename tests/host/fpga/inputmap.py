#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROM the FPGA machines' input cases load: it maps the keyboard's,
the mouse's and the gamepads' blocks into XRAM and stops. The tests read
the blocks at the addresses in its .sym."""

from rp6502_asm import Asm
from rp6502_rom import main

AT_KEYS = 0xFE00
AT_MOUSE = 0xFE40
# Four 10-byte records, one for each player.
AT_PADS = 0xFF00


def inputmap():
    p = Asm()
    # Device 0, channel 0: index 0 is the keyboard, 1 the mouse and 2 the
    # gamepads.
    p.xreg(0, 0, 0, AT_KEYS, AT_MOUSE, AT_PADS)
    p.stp()
    return p


ROMS = {"inputmap": inputmap}
main(globals())
