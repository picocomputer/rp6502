#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# Programs that grow, cut and grow again the .sav that SAVE: is a volume in,
# for test_pfile.cpp, which holds the card's .sav to the Pocket backing's
# rules (src/host/pocket/sw/sav.c). Each prints NAME DONE at its end, or NAME
# FAILED e=<errno> at the first call that fails, and stops.
#
# savgrow writes A.TMP, A_BYTES of A_BYTE, and removes it, which frees the
# volume's last clusters, so the .sav is cut back to the first of them;
# then it writes B.TMP, B_BYTES of B_BYTE, over the same clusters, which
# grows it again. savfar writes FAR_BYTES of FAR_BYTE at FAR_AT in FAR.TMP.
# savretry writes R.TMP, R_BYTES of R_BYTE, once letting every call fail,
# for a card that fails the .sav's first write, then again, where every
# call must work.

from rp6502_asm import (API_A, API_ERRNO, OP_CLOSE, OP_LSEEK, OP_OPEN,
                        OP_REMOVE, OP_WRITE_XSTACK, O_CREAT, O_TRUNC,
                        O_WRONLY, XSTACK, Asm, putc, putnib, puthex)
from rp6502_rom import main

A_BYTE = 0xC3
A_BYTES = 48 * 1024
B_BYTE = 0x3C
B_BYTES = 20 * 1024
FAR_BYTE = 0x5A
FAR_BYTES = 512
FAR_AT = 64 * 1024
R_BYTE = 0x96
R_BYTES = 4 * 1024

# Each write is CHUNK bytes, the most a count of up to 255 chunks needs.
CHUNK = 256

# core/api/std.c maps cc65's whence values 2, 0 and 1 to SEEK_SET, SEEK_CUR
# and SEEK_END.
SEEK_SET_CC65 = 2

FD = 0x0200
LEFT = 0x0201


def start(p, name):
    p.jmp_abs("main")
    p.use(putc, putnib, puthex)
    p.symbol("failed")
    p.say(f"\r\n{name} FAILED e=")
    p.lda_abs(API_ERRNO)
    p.jsr_abs("puthex")
    p.say("\r\n")
    p.stp()
    p.symbol("main")


def check(p):
    """A call's -1 in A and X goes to failed."""
    p.cpx_imm(0xFF)
    with p.branch("bne"):
        p.jmp_abs("failed")


def create(p, path, checked=True):
    p.push_str(path)
    p.store(API_A, O_WRONLY | O_CREAT | O_TRUNC)
    p.call(OP_OPEN)
    p.sta_abs(FD)
    if checked:
        check(p)


def fill(p, byte, count, checked=True):
    """count bytes of byte to FD, CHUNK at a time."""
    assert count % CHUNK == 0 and count // CHUNK <= 255
    loop = p.local("fill")
    push = p.local("push")
    p.store(LEFT, count // CHUNK)
    p.symbol(loop)
    p.ldx_imm(0)
    p.lda_imm(byte)
    p.symbol(push)
    p.sta_abs(XSTACK)
    p.dex()
    p.bne(push)
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_WRITE_XSTACK)
    if checked:
        check(p)
    p.dec_abs(LEFT)
    p.bne(loop)


def close(p, checked=True):
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_CLOSE)
    if checked:
        check(p)


def done(p, name):
    p.say(f"{name} DONE\r\n")
    p.stp()


def savgrow():
    p = Asm()
    start(p, "SAVGROW")
    create(p, "A.TMP")
    fill(p, A_BYTE, A_BYTES)
    close(p)
    p.push_str("A.TMP")
    p.call(OP_REMOVE)
    check(p)
    create(p, "B.TMP")
    fill(p, B_BYTE, B_BYTES)
    close(p)
    done(p, "SAVGROW")
    return p


def savfar():
    p = Asm()
    start(p, "SAVFAR")
    create(p, "FAR.TMP")
    p.pushl(FAR_AT)
    p.push(SEEK_SET_CC65)
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_LSEEK)
    check(p)
    fill(p, FAR_BYTE, FAR_BYTES)
    close(p)
    done(p, "SAVFAR")
    return p


def savretry():
    p = Asm()
    start(p, "SAVRETRY")
    create(p, "R.TMP", False)
    fill(p, R_BYTE, R_BYTES, False)
    close(p, False)
    create(p, "R.TMP")
    fill(p, R_BYTE, R_BYTES)
    close(p)
    done(p, "SAVRETRY")
    return p


ROMS = {"savgrow": savgrow, "savfar": savfar, "savretry": savretry}
main(globals())
