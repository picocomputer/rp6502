#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROMs of test_xreg and test_xregs, which hold what xreg prints to
xreg_console.h, and of test_exitop."""

from rp6502_asm import (API_ERRNO, API_OP, API_SREG, OP_ATTR_GET,
                        OP_ATTR_SET, OP_DROP_XSTACK, OP_EXIT, OP_GMTIME,
                        OP_XREG, RIA_TX, XSTACK, Asm)
from rp6502_rom import main

ATTR_PHI2_KHZ = 0x01
ATTR_CODE_PAGE = 0x02
ATTR_RLN_LENGTH = 0x03
ATTR_LRAND = 0x04
ATTR_BEL = 0x05
ATTR_EXIT_CODE = 0x07
ATTR_SIGINT = 0x08
ATTR_CLK_RUN_MS = 0x10

RIA_VSYNC = 0xFFE3

# Where the program keeps the first LRAND draw.
DRAW = 0x0200


def put_errno(p):
    p.lda_abs(API_ERRNO)
    p.putc_a()
    p.lda_abs(API_ERRNO + 1)
    p.putc_a()


def xreg():
    """Each call's result, A and X, then its errno, printed as it comes."""
    p = Asm()

    def push(*by):
        for v in by:
            p.push(v)

    def pushw(*words):
        for w in words:
            p.pushw(w)

    def result():
        p.putc_a()
        p.txa()
        p.putc_a()
        put_errno(p)

    def op1():
        p.call(OP_XREG)
        result()

    def opn(op, a):
        p.call_a(op, a)
        result()

    def opn_errno(op, a):
        p.call_a(op, a)
        put_errno(p)

    def differ(first):
        """X is 1 when A is not the byte at <first>."""
        p.cmp_abs(first)
        with p.branch("beq"):
            p.ldx_imm(1)

    # ATTR_ERRNO_OPT is set first. Every errno is -1 until a program
    # selects an errno map, so without it every failed call below would
    # print the same errno.
    push(0, 0, 0, 1)  # cc65
    opn(OP_ATTR_SET, 0)

    # The ATTR_CLK_RUN_* reads come before any call that fails. API_ERRNO is
    # zero when a program starts and a successful call leaves it unchanged,
    # so this is the only point where zero shows that none of the four
    # reads failed. Only the errno is printed, because the value a read
    # returns depends on the machine. The Pocket firmware reads the run
    # clock from the MTIME counter, and the emulator computes it from the
    # scanline count.
    for attr in range(ATTR_CLK_RUN_MS, ATTR_CLK_RUN_MS + 4):
        opn_errno(OP_ATTR_GET, attr)

    # ATTR_BEL: 0 mutes the bell and 1 unmutes it. EINVAL is 7, the BEL
    # character, and errno keeps it after the first call that sets it, so
    # nearly every result below prints a BEL. The bell is muted before them.
    opn(OP_ATTR_GET, ATTR_BEL)
    push(0, 0, 0, 0)
    opn(OP_ATTR_SET, ATTR_BEL)
    opn(OP_ATTR_GET, ATTR_BEL)

    # A program's write to VGA channel 15, the control channel, fails with
    # EACCES.
    push(1, 15, 0)
    pushw(0)
    op1()
    # Device 8 is out of range, so the call fails with EINVAL.
    push(8, 0, 0)
    pushw(0)
    op1()
    # Device 7 is the bus's idle message, which no program sends.
    push(7, 0, 0)
    pushw(0)
    op1()
    # An extra byte misaligns the xstack, so the call fails with EINVAL.
    push(1, 0, 0)
    pushw(0)
    push(0xAA)
    op1()
    # A program starts on the console canvas, which is not programmable.
    # Modes 1 through 5 are refused there by vga_prog_fill and
    # vga_prog_sprite; mode 0 is the one that would otherwise slip through
    # vga_prog_exclusive, which is what builds the console itself.
    push(1, 0, 1)
    pushw(0, 0)
    op1()
    # Canvas 1 is 320x240.
    push(1, 0, 0)
    pushw(1)
    op1()
    # Mode 3 is set to 1bpp with its config at $1000, on plane 0 over the
    # whole canvas.
    push(1, 0, 1)
    pushw(3, 0, 0x1000, 0, 0, 0)
    op1()
    # Mode 4 is set to plain sprites with 3 descriptors at $2000, on
    # plane 1.
    push(1, 0, 1)
    pushw(4, 0, 0x2000, 3, 1, 0, 0)
    op1()
    # Mode 4 has no attribute 2, so the call fails with EINVAL.
    push(1, 0, 1)
    pushw(4, 2, 0x2000, 3, 1, 0, 0)
    op1()
    # Mode 5 is set to 4bpp 16x16 sprites with 2 descriptors at $3000, on
    # plane 2.
    push(1, 0, 1)
    pushw(5, 10, 0x3000, 2, 2, 0, 0)
    op1()

    # Mode 0 puts the console on a plane of a graphics canvas, which is
    # allowed, so the refusal above is the console canvas and not mode 0.
    # Plane 1 holds sprites here and no fill, so this disturbs nothing the
    # machine tests read back.
    push(1, 0, 1)
    pushw(0, 1)
    op1()

    # Device 0, channel 0 maps the keyboard at address 0 and the mouse at
    # address 1, so a two-word burst at address 0 sets both.
    push(0, 0, 0)
    pushw(0x1000, 0x1100)
    op1()
    # The address advances across a burst, so two words at address 3 reach
    # address 4, which channel 0 does not have.
    push(0, 0, 3)
    pushw(0x1200, 0x1300)
    op1()

    # A burst may end at index $FF and no further. It fails with EINVAL
    # before it writes anything, rather than wrap to CANVAS and MODE.
    push(2, 0, 0xFF)
    pushw(0, 0)
    op1()
    push(1, 1, 0xFE)
    pushw(0, 0)
    op1()
    push(1, 0, 0xFF)
    pushw(0, 1, 3)
    op1()

    # Device 0, channel 1, register 0 is the PSG pointer. Its 64 bytes may
    # start anywhere they fit in XRAM: at an odd address and across a page,
    # but not past the end of XRAM ($FFC2).
    for at in (0x9000, 0x9001, 0xFFC2, 0x90C2, 0x8000):
        push(0, 1, 0)
        pushw(at)
        op1()

    # Register 1 on the same channel is the OPL pointer. Its 256 bytes may
    # start anywhere they fit in XRAM too: off a page ($F001), but not past
    # the end ($FF01).
    for at in (0xFF01, 0xF001, 0xF000):
        push(0, 1, 1)
        pushw(at)
        op1()

    # The machine has no code page 1252, so that set fails with EINVAL and
    # 850 stays.
    for page in (850, 1252, 437):
        p.pushl(page)
        opn(OP_ATTR_SET, ATTR_CODE_PAGE)
        opn(OP_ATTR_GET, ATTR_CODE_PAGE)

    opn(OP_ATTR_GET, ATTR_EXIT_CODE)
    opn(OP_ATTR_GET, ATTR_SIGINT)

    # 9000 is above PHI2_MAX_KHZ, so that set fails with EINVAL and 1000
    # stays. The last set puts back the rate the program started at.
    opn(OP_ATTR_GET, ATTR_PHI2_KHZ)
    p.pushl(1000)
    opn(OP_ATTR_SET, ATTR_PHI2_KHZ)
    opn(OP_ATTR_GET, ATTR_PHI2_KHZ)
    p.pushl(9000)
    opn(OP_ATTR_SET, ATTR_PHI2_KHZ)
    opn(OP_ATTR_GET, ATTR_PHI2_KHZ)
    p.pushl(8000)
    opn(OP_ATTR_SET, ATTR_PHI2_KHZ)

    # The program compares two LRAND draws and prints only whether they
    # differ, because the emulator bench and the Pocket firmware seed the
    # generator with different values. The generator has full period and
    # its output function is a bijection, so two consecutive draws always
    # differ before the 31-bit mask, and match after it only when bit 31 is
    # their sole difference.
    p.call_a(OP_ATTR_GET, ATTR_LRAND)
    p.sta_abs(DRAW)
    p.stx_abs(DRAW + 1)
    p.lda_abs(API_SREG)
    p.sta_abs(DRAW + 2)
    p.lda_abs(API_SREG + 1)
    p.sta_abs(DRAW + 3)
    put_errno(p)
    p.call_a(OP_ATTR_GET, ATTR_LRAND)
    p.stx_abs(DRAW + 4)
    p.ldx_imm(0)
    differ(DRAW)
    p.lda_abs(DRAW + 4)
    differ(DRAW + 1)
    p.lda_abs(API_SREG)
    differ(DRAW + 2)
    p.lda_abs(API_SREG + 1)
    differ(DRAW + 3)
    p.txa()
    p.putc_a()
    p.pushl(0)
    opn(OP_ATTR_SET, ATTR_LRAND)

    opn(OP_ATTR_GET, ATTR_RLN_LENGTH)
    p.pushl(0)
    opn(OP_ATTR_SET, ATTR_RLN_LENGTH)
    opn(OP_ATTR_GET, ATTR_RLN_LENGTH)
    p.pushl(0x100)
    opn(OP_ATTR_SET, ATTR_RLN_LENGTH)
    p.pushl(254)
    opn(OP_ATTR_SET, ATTR_RLN_LENGTH)

    # GMTIME of 1735732800, 2025-01-01 12:00:00 UTC, a Wednesday.
    # tim_gmtime is the same C on every machine, but on the Pocket it is
    # built for the RV32. The 18 bytes of struct tm are printed as they
    # come off the xstack.
    p.pushl(1735732800)
    p.call(OP_GMTIME)
    for _ in range(18):
        p.lda_abs(XSTACK)
        p.putc_a()

    # DROP needs no spin, so the pushes right after it land on an empty
    # xstack and the call sees exactly them.
    push(0xAA, 0xBB, 0xCC)
    p.store(API_OP, OP_DROP_XSTACK)
    push(0, 0, 0)
    pushw(0x1000)
    op1()

    # ATTR_BEL takes no 2, and the bell stays muted. The attribute acts at
    # once and the console prints at its line's pace, so the BELs already
    # sent have a frame to go out before it is unmuted. Then the last byte is
    # the one BEL that rings.
    push(0, 0, 0, 2)
    opn(OP_ATTR_SET, ATTR_BEL)
    for _ in range(2):
        p.lda_abs(RIA_VSYNC)
        tick = p.symbol(p.local("tick"))
        p.cmp_abs(RIA_VSYNC)
        p.beq(tick)
    push(0, 0, 0, 1)
    p.call_a(OP_ATTR_SET, ATTR_BEL)
    p.call_a(OP_ATTR_GET, ATTR_BEL)
    p.putc_a()
    p.lda_imm(0x07)
    p.putc_a()
    p.stp()
    return p


def exitop():
    """EXIT stops the 6502 before it runs another instruction, so the '!'
    after it is never sent. The C runtimes count on this: neither spins
    after it."""
    p = Asm()
    p.store(RIA_TX, ord("A"))
    p.store(API_OP, OP_EXIT)
    p.store(RIA_TX, ord("!"))
    p.stp()
    return p


ROMS = {"xreg": xreg, "exitop": exitop}
main(globals())
