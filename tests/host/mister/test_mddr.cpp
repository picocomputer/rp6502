/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* mister_ddr, the DDR3's port of the MiSTer core, with the soft CPU's
 * accesses as wiring makes them, held until a clock with the stall low
 * and read two clocks after that one, and the DDR3 as tb_mainss.h serves
 * it: each request held WAIT clocks, a read answered READ_LAG clocks after
 * it is taken. Window 6 is the debug console's block, read and written as
 * memory; window 5's slot registers move a savestate a 64-bit word at a
 * time, as sw/ss.c does, and the two share the port. */

#include "Vmister_ddr.h"

#include "mister_version.h"
#include "tb_mainss.h"
#include "utest.h"

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

static Vmister_ddr *dut;
static tb_mainss ddr;
/* Clocks run, and the most any access was held. */
static long clocks;
static long held_max;
/* Window 5's transfers asked for while the port was busy with another. */
static long ss_behind;

/* The window 5 registers, as sw/bridge.h has them, at their offset in
 * the window. */
#define SS_ADDR 0x04u
#define SS_LO 0x08u
#define SS_HI 0x0Cu
#define SS_CTL 0x10u

/* One clock: the port's inputs from its outputs, then the edge. */
static void tick()
{
    bool busy, ready;
    uint64_t dout = dut->ddr_dout;
    ddr.step(dut->mister_ddr_addr, dut->mister_ddr_din, dut->mister_ddr_be,
             dut->mister_ddr_rd, dut->mister_ddr_we, busy, dout, ready);
    dut->ddr_busy = busy;
    dut->ddr_dout = dout;
    dut->ddr_dout_ready = ready;
    dut->eval();
    dut->clk = 1;
    dut->eval();
    dut->clk = 0;
    dut->eval();
    clocks++;
}

static void ticks(long n)
{
    while (n-- > 0)
        tick();
}

static void reset_bench()
{
    if (dut)
    {
        dut->final();
        delete dut;
    }
    dut = new Vmister_ddr;
    ddr = tb_mainss{};
    clocks = 0;
    held_max = 0;
    ss_behind = 0;
    dut->clk = 0;
    dut->ss_stb = 0;
    dut->dc_stb = 0;
    dut->eval();
    ticks(2);
}

/* An access, held while the stall is high, as wiring holds the soft
 * CPU's. Returns the word read, two clocks after the one that took it. */
static uint32_t access(bool dc, uint32_t addr, bool we, uint32_t wdata = 0,
                       uint8_t wstrb = 0xF)
{
    dut->host_addr = (uint16_t)addr;
    dut->host_we = we;
    dut->host_wdata = wdata;
    dut->host_wstrb = wstrb;
    dut->ss_stb = !dc;
    dut->dc_stb = dc;
    long held = 0;
    for (;;)
    {
        dut->eval();
        bool taken = !dut->mister_ddr_stall;
        if (taken && !dc && we && (addr == SS_HI || addr == SS_CTL) &&
            (dut->mister_ddr_rd || dut->mister_ddr_we))
            ss_behind++;
        tick();
        if (taken)
            break;
        held++;
    }
    if (held > held_max)
        held_max = held;
    dut->ss_stb = 0;
    dut->dc_stb = 0;
    tick();
    uint32_t got = dut->mister_ddr_rdata;
    tick();
    return got;
}

static void dc_write(uint32_t addr, uint32_t v, uint8_t wstrb = 0xF)
{
    access(true, addr, true, v, wstrb);
}

static uint32_t dc_read(uint32_t addr)
{
    return access(true, addr, false);
}

static void ss_write(uint32_t reg, uint32_t v)
{
    access(false, reg, true, v);
}

static uint32_t ss_read(uint32_t reg)
{
    return access(false, reg, false);
}

/* sw/ss.c's wait. */
static void ss_wait()
{
    while (ss_read(SS_CTL) & 1u)
        ;
}

static uint64_t slot_word(uint32_t idx)
{
    return ddr.mem[idx];
}

/* Words and bytes land where their byte enables say, and nothing else of
 * their 64-bit word changes. */
UTEST(mddr, window_6_writes_land_with_their_byte_enables)
{
    reset_bench();
    for (uint32_t i = 0; i < 16; i++)
        ddr.dcon[i] = 0xEE;
    dc_write(0x0, 0x44332211u);
    dc_write(0x4, 0x000000AAu, 0x1);
    dc_write(0x8, 0xBBBB0000u, 0xC);
    dc_write(0xC, 0x00CC0000u, 0x4);
    /* The last is posted, and the DDR3 takes it a few clocks on. */
    ticks(8);
    const uint8_t want[16] = {0x11, 0x22, 0x33, 0x44, 0xAA, 0xEE, 0xEE, 0xEE,
                              0xEE, 0xEE, 0xBB, 0xBB, 0xEE, 0xEE, 0xCC, 0xEE};
    for (int i = 0; i < 16; i++)
        EXPECT_EQ(ddr.dcon[i], want[i]);
    ASSERT_EQ(ddr.dcon_writes, 4L);
    ASSERT_EQ(ddr.outside, 0L);
    ASSERT_EQ(ddr.writes, 0L);
}

/* A read waits for the DDR3's answer and gives the half of the 64-bit word
 * its address names, at any offset in the window. */
UTEST(mddr, window_6_reads_wait_for_the_ddr3)
{
    reset_bench();
    ddr.dcon_set(0x0, 0x01020304u);
    ddr.dcon_set(0x4, 0x05060708u);
    ddr.dcon_set(MISTER_DCON_MAX - 4, 0xCAFEF00Du);
    ASSERT_EQ(dc_read(0x0), 0x01020304u);
    ASSERT_GE(held_max, (long)(tb_mainss::WAIT + tb_mainss::READ_LAG));
    ASSERT_EQ(dc_read(0x4), 0x05060708u);
    ASSERT_EQ(dc_read(MISTER_DCON_MAX - 4), 0xCAFEF00Du);
    ASSERT_EQ(ddr.dcon_reads, 3L);
    /* Written and read back. */
    for (uint32_t a = 0x100; a < 0x140; a += 4)
        dc_write(a, a * 0x01010101u);
    for (uint32_t a = 0x100; a < 0x140; a += 4)
        ASSERT_EQ(dc_read(a), a * 0x01010101u);
    ASSERT_EQ(ddr.outside, 0L);
}

/* A write is posted: the soft CPU runs on, and the next access waits until
 * the DDR3 has taken it, so the two stay in order. */
UTEST(mddr, a_window_6_write_is_posted_and_the_next_access_waits)
{
    reset_bench();
    dut->host_addr = 0x20;
    dut->host_we = 1;
    dut->host_wdata = 0x11111111u;
    dut->host_wstrb = 0xF;
    dut->dc_stb = 1;
    dut->eval();
    ASSERT_FALSE((bool)dut->mister_ddr_stall);
    tick();
    /* The next, at once: held until the first is taken. */
    dut->host_wdata = 0x22222222u;
    long held = 0;
    for (;;)
    {
        dut->eval();
        bool taken = !dut->mister_ddr_stall;
        tick();
        if (taken)
            break;
        held++;
    }
    dut->dc_stb = 0;
    ticks(2);
    ASSERT_GE(held, (long)tb_mainss::WAIT);
    ASSERT_EQ(dc_read(0x20), 0x22222222u);
    ASSERT_EQ(ddr.dcon_writes, 2L);
}

/* A savestate's words, made as sw/ss.c makes them, with the console
 * writing and reading window 6 between and right behind each one: every
 * word lands in its slot in order, every console byte lands, and window
 * 5's request that comes while window 6's write is with the DDR3 waits
 * for it and goes first after it. */
UTEST(mddr, a_savestate_while_the_console_is_busy_is_whole)
{
    reset_bench();
    const uint32_t slot = 2, words = 200;
    ss_wait();
    ss_write(SS_ADDR, slot * tb_mainss::WORDS + 1);
    for (uint32_t i = 0; i < words; i += 2)
    {
        ss_write(SS_LO, 0xA0000000u + i);
        ss_wait();
        /* A console byte is posted, and SS_HI right behind it finds the
         * port busy, so window 5's request waits for it. */
        dc_write(i & 0xFCu, (i & 0xFFu) << (8 * (i & 3)), 1u << (i & 3));
        ss_write(SS_HI, 0xA0000000u + i + 1);
        /* And window 6's read right behind that waits for window 5's. */
        ASSERT_EQ(dc_read(i & 0xFCu) >> (8 * (i & 3)) & 0xFFu, i & 0xFFu);
    }
    ss_wait();
    for (uint32_t i = 0; i < words; i += 2)
    {
        uint64_t w = slot_word(slot * tb_mainss::WORDS + 1 + i / 2);
        ASSERT_EQ((uint32_t)w, 0xA0000000u + i);
        ASSERT_EQ((uint32_t)(w >> 32), 0xA0000000u + i + 1);
    }
    ASSERT_EQ(ss_behind, (long)words / 2);
    ASSERT_EQ(ddr.writes, (long)words / 2);
    ASSERT_EQ(ddr.partial, 0L);
    ASSERT_EQ(ddr.outside, 0L);
    ASSERT_EQ(ddr.dcon_writes, (long)words / 2);
    /* And read back through window 5 with the console between. */
    ss_write(SS_ADDR, slot * tb_mainss::WORDS + 1);
    for (uint32_t i = 0; i < words; i += 2)
    {
        ss_wait();
        ss_write(SS_CTL, 1);
        dc_write(0x200, i);
        ss_wait();
        ASSERT_EQ(ss_read(SS_LO), 0xA0000000u + i);
        ASSERT_EQ(ss_read(SS_HI), 0xA0000000u + i + 1);
    }
    ASSERT_EQ(ss_read(SS_ADDR), slot * tb_mainss::WORDS + 1 + words / 2);
}

/* SS_CTL reads busy only for window 5's own transfer, and a transfer asked
 * for while it is busy is ignored, as before window 6 shared the port. */
UTEST(mddr, window_5_ignores_a_transfer_while_its_own_is_busy)
{
    reset_bench();
    ss_write(SS_ADDR, 7);
    ss_write(SS_LO, 1);
    ss_write(SS_HI, 2);
    ss_write(SS_HI, 3);
    ss_wait();
    ASSERT_EQ(slot_word(7), 0x0000000200000001ull);
    ASSERT_EQ(slot_word(8), 0ull);
    ASSERT_EQ(ss_read(SS_ADDR), 8u);
    ASSERT_EQ(ddr.writes, 1L);
}

/* A read the soft CPU gave up, as at its reset, is answered all the same,
 * and its word is not taken for the next read, of another address. */
UTEST(mddr, a_word_read_for_an_access_gone_is_not_kept)
{
    /* The next read comes while the word is on its way, and after. */
    for (long gap : {1L, 3L, 40L})
    {
        reset_bench();
        ddr.dcon_set(0x40, 0x40404040u);
        ddr.dcon_set(0x80, 0x80808080u);
        dut->host_addr = 0x40;
        dut->host_we = 0;
        dut->dc_stb = 1;
        tick();
        dut->dc_stb = 0;
        ticks(gap);
        ASSERT_EQ(dc_read(0x80), 0x80808080u);
        ASSERT_EQ(dc_read(0x40), 0x40404040u);
        ASSERT_EQ(ddr.dcon_reads, 3L);
    }
}

UTEST_MAIN();
