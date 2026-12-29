# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROMs of the hardware tests: each an .asm file here, and the constants
that make its variants."""

from pathlib import Path

from irq_rom import irq_rom
from rp6asm import Program

HERE = Path(__file__).resolve().parent
LIB = HERE.parents[1] / "lib"


def program(name, **constants):
    p = Program(str(LIB), **constants)
    path = HERE / f"{name}.asm"
    p.source(path.read_text("utf-8"), str(path))
    return p


ROMS = {
    "hil-tput": lambda: program("tput"),
    "hil-tputquiet": lambda: program("tput", AUDIO=0),
    "hil-audio": lambda: program("audio"),
    "hil-bus": lambda: program("bus"),
    "hil-term": lambda: program("term"),
    "hil-term-loaded": lambda: program("term", LOAD=1),
    "hil-sizes": lambda: program("sizes"),
    "hil-wide": lambda: program("wide"),
    "hil-dcon": lambda: program("dcon"),
    "hil-irq": lambda: irq_rom(60000),
    "hil-irq-vsync": lambda: irq_rom(0, 1800),
}
