/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* Two ops finish in regs.sv itself, inside the 6502's write to $FFEF, as the
 * other machines finish them inside the write. DROP ($00) empties the xstack
 * and releases with A = X = 0, so the 6502 can push on the very next cycle.
 * EXIT ($FF) raises regs_hold, which stalls the 6502, until the OS releases
 * $FFF2 with the 6502 already in reset. Word 200 is the xstack pointer and
 * word 192 the guard word at the top of the xstack. */

#include "Vregs.h"
#include "Vregs___024root.h"

#include "utest.h"

static const uint8_t W_CALL = 4; /* $FFF0-$FFF3 */
static const uint8_t W_GUARD = 192;
static const uint8_t W_XSP = 200;
static const uint8_t RS_XSTACK = 0x0C;
static const uint8_t RS_OP = 0x0F;

static Vregs *dut;

static void tick(void)
{
    dut->clk = 0;
    dut->eval();
    dut->clk = 1;
    dut->eval();
    dut->en = 0;
    dut->cs = 0;
    dut->we = 0;
    dut->b_re = 0;
    dut->b_we = 0;
    dut->clk = 0;
    dut->eval();
}

static uint8_t cpu_read(uint8_t rs)
{
    dut->en = 1;
    dut->cs = 1;
    dut->rs = rs;
    dut->clk = 0;
    dut->eval();
    uint8_t v = dut->regs_data;
    tick();
    return v;
}

static void cpu_write(uint8_t rs, uint8_t v)
{
    dut->en = 1;
    dut->cs = 1;
    dut->we = 1;
    dut->rs = rs;
    dut->data_i = v;
    tick();
}

static uint32_t os_read(uint8_t word)
{
    dut->b_re = 1;
    dut->b_word = word;
    dut->clk = 0;
    dut->eval();
    uint32_t v = dut->regs_b_rdata;
    tick();
    return v;
}

static void os_write(uint8_t word, uint32_t v, uint8_t strb = 0xF)
{
    dut->b_we = 1;
    dut->b_word = word;
    dut->b_wstrb = strb;
    dut->b_wdata = v;
    tick();
}

static void power_on(void)
{
    delete dut;
    dut = new Vregs;
    /* The 6502 here captures only where a case says, so every clock is
     * calm unless a case says not. */
    dut->calm = 1;
    for (int i = 0; i < 4; i++)
        tick();
    os_write(W_GUARD, 0x5A);
    os_write(W_XSP, 512);
}

UTEST(opregs, drop_empties_the_xstack_in_its_own_cycle)
{
    power_on();
    cpu_write(RS_XSTACK, 1);
    cpu_write(RS_XSTACK, 2);
    cpu_write(RS_XSTACK, 3);
    ASSERT_EQ(509u, os_read(W_XSP) & 0x3FF);
    cpu_write(RS_OP, 0x00);
    ASSERT_FALSE(dut->regs_api_pending);
    ASSERT_FALSE(dut->regs_hold);
    ASSERT_EQ(512u, os_read(W_XSP) & 0x3FF);
    ASSERT_EQ(0x00, cpu_read(0x12));
    ASSERT_EQ(0x00, cpu_read(0x14));
    ASSERT_EQ(0x00, cpu_read(0x16));
    ASSERT_EQ(0x5A, cpu_read(RS_XSTACK));
}

UTEST(opregs, a_push_right_after_drop_lands)
{
    power_on();
    cpu_write(RS_XSTACK, 1);
    cpu_write(RS_OP, 0x00);
    cpu_write(RS_XSTACK, 0x42);
    ASSERT_EQ(511u, os_read(W_XSP) & 0x3FF);
    ASSERT_EQ(0x42, cpu_read(RS_XSTACK));
}

UTEST(opregs, exit_holds_the_6502_until_released)
{
    power_on();
    cpu_write(RS_OP, 0xFF);
    ASSERT_TRUE(dut->regs_hold);
    ASSERT_TRUE(dut->regs_api_pending);
    uint32_t call = os_read(W_CALL);
    os_write(W_CALL, call & 0xFF00FFFFu);
    ASSERT_FALSE(dut->regs_hold);
}

UTEST(opregs, another_op_does_not_hold)
{
    power_on();
    cpu_write(RS_OP, 0x01);
    ASSERT_FALSE(dut->regs_hold);
    ASSERT_TRUE(dut->regs_api_pending);
}

/* The RW engine's background refill of $FFE4 and $FFE8 lands on a calm
 * clock only. One read on a clock that is not calm waits for the next calm
 * clock, and a newer one read meanwhile takes its place. */
UTEST(opregs, an_rw_refill_waits_for_a_calm_clock)
{
    power_on();
    dut->xr_rdata = 0x11;
    for (int i = 0; i < 4; i++)
        tick();
    ASSERT_EQ(dut->rootp->regs__DOT__regs[4], 0x11);
    ASSERT_EQ(dut->rootp->regs__DOT__regs[8], 0x11);
    dut->calm = 0;
    dut->xr_rdata = 0x22;
    for (int i = 0; i < 4; i++)
    {
        tick();
        ASSERT_EQ(dut->rootp->regs__DOT__regs[4], 0x11);
        ASSERT_EQ(dut->rootp->regs__DOT__regs[8], 0x11);
    }
    dut->xr_rdata = 0x33;
    tick();
    tick();
    dut->calm = 1;
    tick();
    ASSERT_EQ(dut->rootp->regs__DOT__regs[4], 0x33);
    ASSERT_EQ(dut->rootp->regs__DOT__regs[8], 0x33);
}

/* The xstack's guard word takes the soft CPU's stores of a byte or a half
 * as it takes a word's: each byte lane its strobe says, and no other.
 * catches: a guard byte written by another lane's strobe, or not by its
 * own. */
UTEST(opregs, the_guard_takes_each_byte_lane_alone)
{
    power_on();
    os_write(W_GUARD, 0x00000000u);
    static const uint32_t steps[][2] = {
        {0x2, 0x0000BB00u}, {0x8, 0xDD00BB00u},
        {0x1, 0xDD00BB11u}, {0x4, 0xDDCCBB11u}};
    for (auto &st : steps)
    {
        os_write(W_GUARD, 0xDDCCBB11u, (uint8_t)st[0]);
        ASSERT_EQ(st[1], os_read(W_GUARD));
    }
    os_write(W_GUARD, 0x5Au, 0x1);
    cpu_write(RS_OP, 0x00);
    ASSERT_EQ(0x5A, cpu_read(RS_XSTACK));
}

UTEST_MAIN()
