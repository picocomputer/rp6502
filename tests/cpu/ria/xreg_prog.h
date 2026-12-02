/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_CPU_RIA_XREG_PROG_H_
#define _TESTS_CPU_RIA_XREG_PROG_H_

#include "tb_asm.h"
#include "tb_rom.h"

#include <vector>

static void xreg_rom(std::vector<uint8_t> &rom)
{
    tb_asm p;
    auto push = [&](uint8_t v) { p.push(v); };
    auto pushw = [&](uint16_t w) { p.pushw(w); };
    auto op1 = [&]() {
        p.call(0x01);
        p.put_ax();
        p.put_errno();
    };
    auto opn = [&](uint8_t op, uint8_t a) {
        p.call_a(op, a);
        p.put_ax();
        p.put_errno();
    };
    auto opn_errno = [&](uint8_t op, uint8_t a) {
        p.call_a(op, a);
        p.put_errno();
    };
    auto differ = [&](uint16_t first) {
        p.cmp_abs(first);
        p.beq(2);
        p.ldx(1);
    };

    /* ATTR_ERRNO_OPT is set first. Every errno is -1 until a program selects
     * an errno map, so without it every failed call below would print the
     * same errno. */
    push(0); push(0); push(0); push(1); /* cc65 */
    opn(0x0B, 0);

    /* The ATTR_CLK_RUN_* reads come before any call that fails. API_ERRNO is
     * zero when a program starts and a successful call leaves it unchanged,
     * so this is the only point where zero shows that none of the four reads
     * failed. Only the errno is printed, because the value a read returns
     * depends on the machine. The Pocket firmware reads the run clock from
     * the MTIME counter, and the emulator computes it from the scanline
     * count. */
    opn_errno(0x0A, 0x10);
    opn_errno(0x0A, 0x11);
    opn_errno(0x0A, 0x12);
    opn_errno(0x0A, 0x13);

    /* A program's write to VGA channel 15, the control channel, fails with
     * EACCES. */
    push(1); push(15); push(0); pushw(0);
    op1();
    /* Device 8 is out of range, so the call fails with EINVAL. */
    push(8); push(0); push(0); pushw(0);
    op1();
    /* Device 7 is the bus's idle message, which no program sends. */
    push(7); push(0); push(0); pushw(0);
    op1();
    /* An extra byte misaligns the xstack, so the call fails with EINVAL. */
    push(1); push(0); push(0); pushw(0); push(0xAA);
    op1();
    /* A program starts on the console canvas, which is not programmable.
     * Modes 1 through 5 are refused there by vga_prog_fill and
     * vga_prog_sprite; mode 0 is the one that would otherwise slip through
     * vga_prog_exclusive, which is what builds the console itself. */
    push(1); push(0); push(1); pushw(0); pushw(0);
    op1();
    /* Canvas 1 is 320x240. */
    push(1); push(0); push(0); pushw(1);
    op1();
    /* Mode 3 is set to 1bpp with its config at $1000, on plane 0 over the
     * whole canvas. */
    push(1); push(0); push(1);
    pushw(3); pushw(0); pushw(0x1000); pushw(0); pushw(0); pushw(0);
    op1();
    /* Mode 4 is set to plain sprites with 3 descriptors at $2000, on
     * plane 1. */
    push(1); push(0); push(1);
    pushw(4); pushw(0); pushw(0x2000); pushw(3); pushw(1);
    pushw(0); pushw(0);
    op1();
    /* Mode 4 has no attribute 2, so the call fails with EINVAL. */
    push(1); push(0); push(1);
    pushw(4); pushw(2); pushw(0x2000); pushw(3); pushw(1);
    pushw(0); pushw(0);
    op1();
    /* Mode 5 is set to 4bpp 16x16 sprites with 2 descriptors at $3000, on
     * plane 2. */
    push(1); push(0); push(1);
    pushw(5); pushw(10); pushw(0x3000); pushw(2); pushw(2);
    pushw(0); pushw(0);
    op1();

    /* Mode 0 puts the console on a plane of a graphics canvas, which is
     * allowed, so the refusal above is the console canvas and not mode 0.
     * Plane 1 holds sprites here and no fill, so this disturbs nothing the
     * machine tests read back. */
    push(1); push(0); push(1); pushw(0); pushw(1);
    op1();

    /* Device 0, channel 0 maps the keyboard at address 0 and the mouse at
     * address 1, so a two-word burst at address 0 sets both. */
    push(0); push(0); push(0); pushw(0x1000); pushw(0x1100);
    op1();
    /* The address advances across a burst, so two words at address 3 reach
     * address 4, which channel 0 does not have. */
    push(0); push(0); push(3); pushw(0x1200); pushw(0x1300);
    op1();

    /* A burst may end at index $FF and no further. It fails with EINVAL
     * before it writes anything, rather than wrap to CANVAS and MODE. */
    push(2); push(0); push(0xFF); pushw(0); pushw(0);
    op1();
    push(1); push(1); push(0xFE); pushw(0); pushw(0);
    op1();
    push(1); push(0); push(0xFF); pushw(0); pushw(1); pushw(3);
    op1();

    /* Device 0, channel 1, register 0 is the PSG pointer. Its 64 bytes may
     * start anywhere they fit in XRAM. */
    push(0); push(1); push(0); pushw(0x9000);
    op1();
    push(0); push(1); push(0); pushw(0x9001); /* odd */
    op1();
    push(0); push(1); push(0); pushw(0xFFC2); /* runs past the end of XRAM */
    op1();
    push(0); push(1); push(0); pushw(0x90C2); /* crosses a page */
    op1();
    push(0); push(1); push(0); pushw(0x8000);
    op1();

    /* Register 1 on the same channel is the OPL pointer. Its 256 bytes may
     * start anywhere they fit in XRAM too. */
    push(0); push(1); push(1); pushw(0xFF01); /* runs past the end of XRAM */
    op1();
    push(0); push(1); push(1); pushw(0xF001); /* not on a page */
    op1();
    push(0); push(1); push(1); pushw(0xF000);
    op1();

    /* Attribute 5 is ATTR_BEL, where 0 mutes the bell and 1 unmutes it. */
    opn(0x0A, 5);
    push(0); push(0); push(0); push(0);
    opn(0x0B, 5);
    opn(0x0A, 5);
    p.lda(0x07); /* BEL, muted */
    p.put_a();
    push(0); push(0); push(0); push(2); /* out of range */
    opn(0x0B, 5);
    push(0); push(0); push(0); push(1);
    opn(0x0B, 5);
    p.lda(0x07); /* BEL, rings */
    p.put_a();

    /* Attribute 2 is ATTR_CODE_PAGE. The machine has no page 1252, so that
     * set fails with EINVAL and 850 stays. */
    push(0); push(0); push(3); push(0x52); /* 850 */
    opn(0x0B, 2);
    opn(0x0A, 2);
    push(0); push(0); push(4); push(0xE4); /* 1252 */
    opn(0x0B, 2);
    opn(0x0A, 2);
    push(0); push(0); push(1); push(0xB5); /* 437 */
    opn(0x0B, 2);
    opn(0x0A, 2);

    /* Attributes 7 and 8 are ATTR_EXIT_CODE and ATTR_SIGINT. */
    opn(0x0A, 7);
    opn(0x0A, 8);

    /* Attribute 1 is ATTR_PHI2_KHZ. 9000 is above PHI2_MAX_KHZ, so that set
     * fails with EINVAL and 1000 stays. The last set puts back the rate the
     * program started at. */
    opn(0x0A, 1);
    p.pushl(1000);
    opn(0x0B, 1);
    opn(0x0A, 1);
    p.pushl(9000);
    opn(0x0B, 1);
    opn(0x0A, 1);
    p.pushl(8000);
    opn(0x0B, 1);

    /* Attribute 4 is ATTR_LRAND. The program compares two draws and prints
     * only whether they differ, because the emulator bench and the Pocket
     * firmware seed the generator with different values. The generator has
     * full period and its output function is a bijection, so two consecutive
     * draws always differ before the 31-bit mask, and match after it only when
     * bit 31 is their sole difference. */
    p.call_a(0x0A, 4);
    p.sta(0x0200);
    p.stx(0x0201);
    p.lda_abs(TB_API_SREG);
    p.sta(0x0202);
    p.lda_abs(TB_API_SREG + 1);
    p.sta(0x0203);
    p.put_errno();
    p.call_a(0x0A, 4);
    p.stx(0x0204);
    p.ldx(0);
    differ(0x0200);
    p.lda_abs(0x0204);
    differ(0x0201);
    p.lda_abs(TB_API_SREG);
    differ(0x0202);
    p.lda_abs(TB_API_SREG + 1);
    differ(0x0203);
    p.put_x();
    p.pushl(0);
    opn(0x0B, 4);

    /* Attribute 3 is ATTR_RLN_LENGTH. */
    opn(0x0A, 3);
    p.pushl(0);
    opn(0x0B, 3);
    opn(0x0A, 3);
    p.pushl(0x100);
    opn(0x0B, 3);
    p.pushl(254);
    opn(0x0B, 3);

    /* GMTIME ($3A) of 1735732800, 2025-01-01 12:00:00 UTC, a Wednesday.
     * tim_gmtime is the same C on every machine, but on the Pocket it is
     * built for the RV32. The 18 bytes of struct tm are printed as they
     * come off the xstack. */
    p.pushl(1735732800);
    p.call(0x3A);
    for (int i = 0; i < 18; i++)
    {
        p.lda_abs(TB_XSTACK);
        p.put_a();
    }

    /* DROP ($00) needs no spin, so the pushes right after it land on an
     * empty xstack and the call sees exactly them. */
    push(0xAA); push(0xBB); push(0xCC);
    p.store(TB_API_OP, 0x00);
    push(0); push(0); push(0); pushw(0x1000);
    op1();
    p.stp();

    rom = tb_rom_image(TB_ORG, p.b);
}

/* What xreg_rom prints. A result is four bytes, or two where only the
 * errno is printed. The LRAND comparison prints one byte, and a BEL is one
 * 0x07 byte. GMTIME's struct tm is the 18 bytes before the last result:
 * 0 s, 0 min, hour 12, day 1, month 0, year 125, Wednesday, day 0 of the
 * year, no summer time, each an int16. */
static const uint8_t xreg_console[] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0x03, 0x00, 0xFF, 0xFF, 0x07, 0x00, 0xFF, 0xFF, 0x07, 0x00,
    0xFF, 0xFF, 0x07, 0x00, 0xFF, 0xFF, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00,
    0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0xFF, 0xFF, 0x07, 0x00,
    0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00,
    0xFF, 0xFF, 0x07, 0x00, 0xFF, 0xFF, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00,
    0xFF, 0xFF, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00,
    0xFF, 0xFF, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00,
    0xFF, 0xFF, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00,
    0x01, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00,
    0x07, 0xFF, 0xFF, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x07, 0x00, 0x00,
    0x07, 0x00, 0x52, 0x03, 0x07, 0x00, 0xFF, 0xFF, 0x07, 0x00, 0x52, 0x03,
    0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0xB5, 0x01, 0x07, 0x00, 0x00, 0x00,
    0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x40, 0x1F, 0x07, 0x00, 0x00, 0x00,
    0x07, 0x00, 0xE8, 0x03, 0x07, 0x00, 0xFF, 0xFF, 0x07, 0x00, 0xE8, 0x03,
    0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x07, 0x00, 0x01, 0xFF, 0xFF, 0x07,
    0x00, 0xFE, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x07,
    0x00, 0xFF, 0xFF, 0x07, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x0C, 0x00, 0x01, 0x00, 0x00, 0x00, 0x7D, 0x00, 0x03, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00,
};

#endif /* _TESTS_CPU_RIA_XREG_PROG_H_ */
