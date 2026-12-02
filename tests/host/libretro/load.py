#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROMs of test_load, the libretro core's loading cases. Each leaves
what it found in XRAM at XRAM_OUT, where the frontend reads it."""

from rp6502_asm import (API_A, O_CREAT, O_TRUNC, O_WRONLY, OP_ARGV,
                        OP_CHDIR, OP_CLOSE, OP_EXEC, OP_MKDIR, OP_OPEN,
                        OP_WRITE_XSTACK, RW0_ADDR, RW0_DATA, XSTACK, Asm)
from rp6502_rom import main

XRAM_OUT = 0x0100
# The program EXEC names. A game player refuses EXEC whatever it names.
EXEC_TARGET = "exec_target.rp6502"
FD = 0x0200


def out(p):
    p.store(RW0_ADDR, XRAM_OUT & 0xFF)
    p.store(RW0_ADDR + 1, XRAM_OUT >> 8)


def argv():
    """Copies the argv block, an offset table and then argv[0], to
    XRAM_OUT."""
    p = Asm()
    p.call(OP_ARGV)
    out(p)
    p.ldx_imm(0)
    p.symbol("copy")
    p.lda_abs(XSTACK)
    p.sta_abs(RW0_DATA)
    p.inx()
    p.bne("copy")
    p.stp()
    return p


def save():
    """Writes "ok" to SAVE:fe.sav."""
    p = Asm()
    p.push_str("SAVE:fe.sav")
    p.call_a(OP_OPEN, O_WRONLY | O_CREAT | O_TRUNC)
    p.sta_abs(FD)
    p.push(ord("k"))
    p.push(ord("o"))
    for op in (OP_WRITE_XSTACK, OP_CLOSE):
        p.lda_abs(FD)
        p.sta_abs(API_A)
        p.call(op)
    p.stp()
    return p


def exec_():
    """Writes $EE to XRAM_OUT, EXECs EXEC_TARGET, then writes $77 to
    XRAM_OUT + 1, which only a refused EXEC returns to."""
    p = Asm()
    p.poke(XRAM_OUT, 0xEE)
    p.push_str(EXEC_TARGET)
    p.pushw(0)  # the zero pair that ends the offset table
    p.pushw(4)  # the offset of argv[0]
    p.call(OP_EXEC)
    p.poke(XRAM_OUT + 1, 0x77)
    p.stp()
    return p


def chdir():
    """Makes the folder SAVE:sub and moves into it, with each result at
    XRAM_OUT and XRAM_OUT + 1: 0 for a call that worked."""
    p = Asm()
    out(p)
    for op in (OP_MKDIR, OP_CHDIR):
        p.push_str("SAVE:sub")
        p.call(op)
        p.sta_abs(RW0_DATA)
    p.stp()
    return p


ROMS = {"load_argv": argv, "load_save": save, "load_exec": exec_,
        "load_chdir": chdir}
main(globals())
