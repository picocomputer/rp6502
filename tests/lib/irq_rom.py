# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROM of cpu/ria/opirq.asm, for the hardware test."""

from pathlib import Path

from rp6asm import Program

LIB = Path(__file__).resolve().parent
SOURCE = LIB.parent / "cpu" / "ria" / "opirq.asm"


def irq_rom(calls, frames=0):
    """Makes `calls` calls, 1 to 65535, then prints irq_result's line. With
    `frames` it makes none and takes VSYNC alone for that many frames."""
    p = Program(str(LIB), CALLS=calls, FRAMES=frames)
    p.source(SOURCE.read_text("utf-8"), str(SOURCE))
    return p


def irq_result(line):
    """The interrupts of finished calls, the bad ones, and the VSYNCs taken
    twice, of the line the ROM prints."""
    at = line.index("irq") + 3
    return (int(line[at:at + 4], 16), int(line[at + 4:at + 6], 16),
            int(line[at + 6:at + 8], 16))
