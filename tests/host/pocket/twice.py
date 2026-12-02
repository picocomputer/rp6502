#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROM of pfile.a_window_filled_again_is_read_again. It writes old! at
the start of a file and new! at TWICE_AT, then reads and prints four bytes
at the start, four at TWICE_AT and the first four again, and a line end."""

from rp6502_asm import (O_CREAT, O_RDONLY, O_TRUNC, O_WRONLY, OP_CLOSE,
                        OP_LSEEK, OP_OPEN, OP_READ_XSTACK, OP_WRITE_XSTACK,
                        API_A, SEEK_SET, XSTACK, Asm)
from rp6502_rom import main

TWICE_AT = 0x2000
FD = 0x0200


def twice():
    p = Asm()

    def fd_call(op):
        p.lda_abs(FD)
        p.sta_abs(API_A)
        p.call(op)

    def seek(at):
        p.pushl(at)
        p.push(SEEK_SET)
        fd_call(OP_LSEEK)

    def write(text):
        for c in reversed(text.encode()):
            p.push(c)
        fd_call(OP_WRITE_XSTACK)

    p.push_str("twice.dat")
    p.call_a(OP_OPEN, O_WRONLY | O_CREAT | O_TRUNC)
    p.sta_abs(FD)
    write("old!")
    seek(TWICE_AT)
    write("new!")
    fd_call(OP_CLOSE)
    p.push_str("twice.dat")
    p.call_a(OP_OPEN, O_RDONLY)
    p.sta_abs(FD)
    for at in (None, TWICE_AT, 0):
        if at is not None:
            seek(at)
        p.pushw(4)
        fd_call(OP_READ_XSTACK)
        for _ in range(4):
            p.lda_abs(XSTACK)
            p.putc_a()
    for c in b"\r\n":
        p.lda_imm(c)
        p.putc_a()
    p.stp()
    return p


ROMS = {"twice": twice}
main(globals())
