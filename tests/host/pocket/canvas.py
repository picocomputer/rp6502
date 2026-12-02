#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROMs of test_pocket's canvas case: each sets one canvas and stops.
Canvases 4 and 6 are codes 100 and 110, so between them every bit of the
code changes."""

from rp6502_asm import Asm
from rp6502_rom import main


def canvas(code):
    def build():
        p = Asm()
        p.xreg(1, 0, 0, code)
        p.stp()
        return p
    return build


ROMS = {"canvas4": canvas(4), "canvas6": canvas(6)}
main(globals())
