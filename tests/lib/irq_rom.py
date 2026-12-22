# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""The ROM of the finished-op interrupt, for the machine tests and for the
hardware one.

The handler makes every call. Each interrupt checks the call that finished
and starts the next, after a DROP, which is no call and must not interrupt.
VSYNC interrupts too, and the main program writes XRAM all the while."""

from rp6502_asm import (API_A, API_OP, OP_ATTR_GET, RIA_VSYNC,
                        RW0_DATA, Asm, putc, puthex, putnib)

RIA_IRQ, RIA_BUSY = 0xFFF0, 0xFFF2
IRQ_VSYNC, IRQ_OP = 0x80, 0x20
ATTR_CODE_PAGE = 0x02
CODE_PAGE_LOW = 437 & 0xFF
STALL_FRAMES = 60

LEFT, TAKEN, BAD, SAME, LAST, FLAGS, STALL, FRAMES = (
    0x10, 0x12, 0x14, 0x15, 0x16, 0x17, 0x18, 0x1A)


def irq_rom(calls, frames=0):
    """Makes `calls` calls, 1 to 65535, then prints irq_result's line. With
    `frames` it makes none and takes VSYNC alone for that many frames."""
    p = Asm()

    def bump(at):
        """Counts up, and stops at $FF."""
        p.inc_zp(at)
        with p.branch("bne"):
            p.dec_zp(at)

    def start():
        p.stz_abs(API_OP)
        p.store(API_A, ATTR_CODE_PAGE)
        p.store(API_OP, OP_ATTR_GET)

    p.jmp_abs("main")

    irq = p.here()
    p.pha()
    p.lda_abs(RIA_IRQ)
    p.sta_zp(FLAGS)
    p.and_imm(IRQ_VSYNC | (0 if frames else IRQ_OP))
    with p.branch("bne"):
        bump(BAD)  # an interrupt with nothing behind it
    p.lda_zp(FLAGS)
    p.and_imm(IRQ_OP)
    with p.branch("beq"):
        p.inc_zp(TAKEN)
        with p.branch("bne"):
            p.inc_zp(TAKEN + 1)
        p.bit_abs(RIA_BUSY)
        with p.branch("bpl"):
            bump(BAD)  # the call is still running
        p.lda_abs(API_A)
        p.cmp_imm(CODE_PAGE_LOW)
        with p.branch("beq"):
            bump(BAD)
        p.stz_zp(STALL)
        p.lda_zp(LEFT)
        with p.branch("bne"):
            p.dec_zp(LEFT + 1)
        p.dec_zp(LEFT)
        p.lda_zp(LEFT)
        p.ora_zp(LEFT + 1)
        with p.branch("beq"):
            start()
    p.lda_zp(FLAGS)
    with p.branch("bpl"):
        p.lda_abs(RIA_VSYNC)
        p.cmp_zp(LAST)
        with p.branch("bne"):
            bump(SAME)  # a VSYNC taken twice
        p.sta_zp(LAST)
    p.pla()
    p.rti()

    p.symbol("main")
    for at, v in ((LEFT, calls & 0xFF), (LEFT + 1, calls >> 8), (TAKEN, 0),
                  (TAKEN + 1, 0), (BAD, 0), (SAME, 0), (STALL, 0),
                  (FRAMES, frames & 0xFF), (FRAMES + 1, frames >> 8)):
        p.lda_imm(v)
        p.sta_zp(at)
    p.lda_abs(RIA_VSYNC)
    p.sta_zp(LAST)
    # The write clears what is pending, so the calls start after it.
    p.store(RIA_IRQ, IRQ_VSYNC | (0 if frames else IRQ_OP))
    p.cli()
    if not frames:
        start()

    # To the last call, or until none has finished for STALL_FRAMES.
    p.ldx_abs(RIA_VSYNC)
    p.symbol("work")
    p.sta_abs(RW0_DATA)
    if not frames:
        p.lda_zp(LEFT)
        p.ora_zp(LEFT + 1)
        p.beq("over")
    p.cpx_abs(RIA_VSYNC)
    p.beq("work")
    p.ldx_abs(RIA_VSYNC)
    if frames:
        p.lda_zp(FRAMES)
        with p.branch("bne"):
            p.dec_zp(FRAMES + 1)
        p.dec_zp(FRAMES)
        p.lda_zp(FRAMES)
        p.ora_zp(FRAMES + 1)
        p.bne("work")
    else:
        p.inc_zp(STALL)
        p.lda_zp(STALL)
        p.cmp_imm(STALL_FRAMES)
        p.bcc("work")
    p.symbol("over")
    # Three frames more, for an interrupt that should not come.
    p.ldy_imm(3)
    p.symbol("tail")
    p.lda_abs(RIA_VSYNC)
    p.symbol("tick")
    p.cmp_abs(RIA_VSYNC)
    p.beq("tick")
    p.dey()
    p.bne("tail")
    p.sei()
    p.stz_abs(RIA_IRQ)
    p.say("irq")
    for at in (TAKEN + 1, TAKEN, BAD, SAME):
        p.lda_zp(at)
        p.jsr_abs("puthex")
    p.say("\r\n")
    p.stp()
    p.use(putc, puthex, putnib)
    p.rom.add_irq_vector(irq)
    return p


def irq_result(line):
    """The interrupts of finished calls, the bad ones, and the VSYNCs taken
    twice, of the line the ROM prints."""
    at = line.index("irq") + 3
    return (int(line[at:at + 4], 16), int(line[at + 4:at + 6], 16),
            int(line[at + 6:at + 8], 16))
