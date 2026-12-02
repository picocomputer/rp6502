#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
#
# The program writes probe.dat on SAVE:, its working directory, then reads
# it over and over, and prints a count so that console output lost across a
# sleep shows as a gap in the count after a wake. Each number is five console bytes, so
# the sixteen bytes that the RIA's TX queue in core/ria/regs.sv holds span at
# most four numbers.
#
# sleepcp does the same in code page 850, which it sets first, with a file
# whose name has a byte that names another character in 437, the page the
# machine starts in: a wake must take the name in 850 again to reopen it.
# It also keeps its ROM's asset open on ROM: and reads a chunk of it after
# each chunk of the file, so a wake must reopen both where they were. Its
# file is 16 units long, so the reads after a wake still reach the end and
# the rewind.
#
# sleepheld does the same as sleepfile, but first opens held.dat for writing
# and keeps it open, so every save it is asked for is refused.

from rp6502_asm import (API_A, API_ERRNO, OP_ATTR_SET, OP_CLOSE, OP_LSEEK,
                        OP_OPEN,
                        OP_READ_XSTACK, OP_WRITE_XSTACK, O_CREAT, O_RDONLY,
                        O_TRUNC, O_WRONLY, XSTACK, Asm, putc, putnib, puthex)
from rp6502_rom import main

NAME = "probe.dat"
# 0x9B is o-slash in 850 and the cent sign in 437.
CP_NAME = b"\x9b.dat"
CP = 850
ATTR_CODE_PAGE = 0x02
CHUNK = 16

# UNIT is CHUNK bytes long, so each correct read begins with UNIT's first
# byte.
UNIT = b"0123456789ABCDEF"
UNITS = 64
CP_UNITS = 16
ASSET = "unit"
ASSET_UNITS = 4

# core/api/std.c maps cc65's whence values 2, 0 and 1 to SEEK_SET, SEEK_CUR
# and SEEK_END.
SEEK_SET_CC65 = 2

FD = 0x0200
LO = 0x0201
HI = 0x0202
HEAD = 0x0203
LEFT = 0x0204
HELD = 0x0205
HELD_NAME = "held.dat"
# With the asset, the fd read next, which alternates between FD and AFD.
AFD = 0x0206
CUR = 0x0207


def prog(name=NAME, cp=None, held=False, units=UNITS, asset=False):
    p = Asm()
    p.jmp_abs("main")
    p.use(putc, putnib, puthex)

    def message(name, body):
        p.symbol(name)
        body()
        p.rts()

    message("say_openfail", lambda: (
        p.say("\r\nFILE OPEN FAILED e="),
        p.lda_abs(API_ERRNO), p.jsr_abs("puthex"), p.say("\r\n")))
    message("say_readfail", lambda: (
        p.say("\r\nREAD FAILED e="),
        p.lda_abs(API_ERRNO), p.jsr_abs("puthex"), p.say("\r\n")))
    message("say_crooked", lambda: (
        p.say("\r\nCHUNK CROOKED head="),
        p.lda_abs(HEAD), p.jsr_abs("puthex"), p.say("\r\n")))

    message("say_writefail", lambda: (
        p.say("\r\nFILE WRITE FAILED e="),
        p.lda_abs(API_ERRNO), p.jsr_abs("puthex"), p.say("\r\n")))

    p.symbol("main")
    if cp:
        p.pushw(cp)
        p.call_a(OP_ATTR_SET, ATTR_CODE_PAGE)
    if held:
        p.push_str(HELD_NAME)
        p.store(API_A, O_WRONLY | O_CREAT | O_TRUNC)
        p.call(OP_OPEN)
        p.sta_abs(HELD)
        p.cmp_imm(0xFF)
        with p.branch("bne"):
            p.jsr_abs("say_openfail")
            p.stp()
    p.push_str(name)
    p.store(API_A, O_WRONLY | O_CREAT | O_TRUNC)
    p.call(OP_OPEN)
    p.sta_abs(FD)
    p.cmp_imm(0xFF)
    with p.branch("bne"):
        p.jsr_abs("say_openfail")
        p.stp()
    p.store(LEFT, units)
    p.symbol("unit")
    for c in reversed(UNIT):
        p.push(c)
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_WRITE_XSTACK)
    p.cpx_imm(0xFF)
    with p.branch("bne"):
        p.jsr_abs("say_writefail")
        p.stp()
    p.dec_abs(LEFT)
    p.bne("unit")
    p.lda_abs(FD)
    p.sta_abs(API_A)
    p.call(OP_CLOSE)

    p.push_str(name)
    p.store(API_A, O_RDONLY)
    p.call(OP_OPEN)
    p.sta_abs(FD)
    p.cmp_imm(0xFF)
    p.bne("opened")
    p.jsr_abs("say_openfail")
    p.stp()

    p.symbol("opened")
    # The fd the loop reads. Without the asset it is always FD.
    fd = FD
    if asset:
        p.push_str("ROM:" + ASSET)
        p.store(API_A, O_RDONLY)
        p.call(OP_OPEN)
        p.sta_abs(AFD)
        p.cmp_imm(0xFF)
        with p.branch("bne"):
            p.jsr_abs("say_openfail")
            p.stp()
        p.lda_abs(FD)
        p.sta_abs(CUR)
        fd = CUR
    p.store(LO, 0)
    p.store(HI, 0)
    p.say("counting, reading " + (f"in {cp}" if cp else name) + "\r\n")

    p.symbol("loop")
    p.push(0)
    p.push(CHUNK)
    p.lda_abs(fd)
    p.sta_abs(API_A)
    p.call(OP_READ_XSTACK)

    # A read returns its count with the low byte in A and the high byte in X.
    # A count is at most 512, the size of the xstack, so X is $FF only when
    # the read fails and returns -1.
    p.cpx_imm(0xFF)
    p.bne("read_ok")
    p.jsr_abs("say_readfail")
    p.jmp_abs("loop")

    p.symbol("read_ok")
    p.tax()
    p.bne("have_bytes")
    p.symbol("rewind")
    for _ in range(4):
        p.push(0)
    p.push(SEEK_SET_CC65)
    p.lda_abs(fd)
    p.sta_abs(API_A)
    p.call(OP_LSEEK)
    p.jmp_abs("loop")

    # The rest of the chunk is popped, even though nothing uses it, because
    # the next read fails with EINVAL when its arguments are pushed on top of
    # bytes left on the xstack.
    p.symbol("have_bytes")
    p.lda_abs(XSTACK)
    p.sta_abs(HEAD)
    p.dex()
    p.beq("drained")
    p.symbol("drain")
    p.lda_abs(XSTACK)
    p.dex()
    p.bne("drain")

    p.symbol("drained")
    p.lda_abs(HEAD)
    p.cmp_imm(UNIT[0])
    p.beq("aligned")
    p.jsr_abs("say_crooked")

    p.symbol("aligned")
    p.inc_abs(LO)
    p.bne("show")
    p.inc_abs(HI)
    p.symbol("show")
    p.lda_abs(HI)
    p.jsr_abs("puthex")
    p.lda_abs(LO)
    p.jsr_abs("puthex")
    p.lda_imm(ord(" "))
    p.jsr_abs("putc")
    if asset:
        p.lda_abs(CUR)
        p.cmp_abs(FD)
        p.bne("to_file")
        p.lda_abs(AFD)
        p.sta_abs(CUR)
        p.jmp_abs("loop")
        p.symbol("to_file")
        p.lda_abs(FD)
        p.sta_abs(CUR)
    p.jmp_abs("loop")
    return p


def sleepcp():
    p = prog(CP_NAME, CP, units=CP_UNITS, asset=True)
    p.rom.add_asset(ASSET, UNIT * ASSET_UNITS)
    return p


ROMS = {"sleepfile": prog, "sleepcp": sleepcp,
        "sleepheld": lambda: prog(held=True)}
main(globals())
