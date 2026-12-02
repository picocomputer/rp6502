/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The MiSTer's memory, mister_mem in front of mister_ddr (tb_mddr.sv),
 * with the cache's line as mister_core has it, and the soft CPU's
 * accesses as wiring makes them: a staging access
 * held until a clock with the stall low, which gives a read's word; a
 * line held until line_done, as the cache holds one; a window 6 access
 * held while it stalls and read two clocks after the clock that takes
 * it; and the boot loader's halfword held until it is taken. The DDR3,
 * its port and the terminator in front of it are tb_mainss.h's, with its
 * random latency in the staging and window 6 cases and those named for
 * it. */

#include "Vtb_mddr.h"

#include "mister_version.h"
#include "tb_mainss.h"
#include "utest.h"

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

typedef Vtb_mddr dut_t;
static dut_t *dut;
static tb_mainss ddr;
/* Clocks run, and the most any access was held. */
static long clocks;
static long held_max;
/* sys_top's RESET, as the test drives it. */
static bool sys_reset;

/* The commands the DDR3 took, in order: a read or the first word of a
 * write, with its address and burst count, and the words of each. */
struct cmd
{
    bool we;
    uint32_t addr;
    uint8_t beats;
    uint8_t be;
};
static std::vector<cmd> cmds;
static int wr_left;

/* The cache's line: its words, its bytes, and the DDR3's words in it. */
#define LINE_WORDS ((uint32_t)sizeof(dut_t::line_wdata) / 4u)
#define LINE_BYTES (LINE_WORDS * 4u)
#define LINE_BEATS (LINE_BYTES / 8u)

#define MEM_WORD (MISTER_MEM_BASE / 8u)
/* The soft CPU's memory in the DDR3. */
#define MEM(a) (MISTER_MEM_BASE + (uint32_t)(a))

/* One clock: the port's inputs from its outputs, then the edge. */
static void tick()
{
    tb_mainss::port p = {};
    p.addr = dut->tb_mddr_addr;
    p.din = dut->tb_mddr_din;
    p.be = dut->tb_mddr_be;
    p.burstcnt = dut->tb_mddr_burstcnt;
    p.rd = dut->tb_mddr_rd;
    p.we = dut->tb_mddr_we;
    ddr.step(p, sys_reset);
    if (wr_left > 0)
        wr_left -= p.we && !p.busy;
    else if ((p.rd || p.we) && !p.busy)
    {
        cmds.push_back({(bool)p.we, p.addr, p.burstcnt, p.be});
        if (p.we)
            wr_left = p.burstcnt - 1;
    }
    dut->sys_reset = sys_reset;
    dut->ddr_busy = p.busy;
    dut->ddr_dout = p.dout;
    dut->ddr_dout_ready = p.ready;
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
    dut = new dut_t;
    ddr = tb_mainss{};
    clocks = 0;
    held_max = 0;
    sys_reset = false;
    cmds.clear();
    wr_left = 0;
    dut->clk = 0;
    dut->rst_n = 1;
    dut->eval();
    ticks(4);
}

/* RESET's length in the cases that raise it. mister_ddr rests on RESET
 * being held far longer than any read takes, so a read the terminator
 * passed on has all its words before the hold ends. */
#define RESET_CLOCKS 256L
static_assert(RESET_CLOCKS > tb_mainss::JITTER_WAIT_MAX
                  + tb_mainss::JITTER_LAG_MAX + 4 * LINE_BEATS,
              "RESET must outlast the slowest read");

/* The guards of tb_mainss.h, which every case expects to stay 0. */
#define ASSERT_GUARDS()                         \
    do                                          \
    {                                           \
        ASSERT_EQ(ddr.outside, 0L);             \
        ASSERT_EQ(ddr.cut, 0L);                 \
        ASSERT_EQ(ddr.while_reset, 0L);         \
    } while (0)

/* A window 6 access, held while the stall is high, as wiring holds the
 * soft CPU's. Returns the word read, two clocks after the one that took
 * it. */
static uint32_t dc_access(uint32_t addr, bool we, uint32_t wdata = 0,
                          uint8_t wstrb = 0xF)
{
    dut->host_addr = (uint16_t)addr;
    dut->host_we = we;
    dut->host_wdata = wdata;
    dut->host_wstrb = wstrb;
    dut->dc_stb = 1;
    long held = 0;
    for (;;)
    {
        dut->eval();
        bool taken = !dut->tb_mddr_stall;
        tick();
        if (taken)
            break;
        held++;
    }
    if (held > held_max)
        held_max = held;
    dut->dc_stb = 0;
    tick();
    uint32_t got = dut->tb_mddr_rdata;
    tick();
    return got;
}

static void dc_write(uint32_t addr, uint32_t v, uint8_t wstrb = 0xF)
{
    dc_access(addr, true, v, wstrb);
}

static uint32_t dc_read(uint32_t addr)
{
    return dc_access(addr, false);
}

/* A staging access, as wiring makes one: held until a clock with the
 * stall low, which is the clock that takes it and gives a read's word.
 * One held past all reason is let go, its word not the one asked for. */
static uint32_t stage(uint32_t addr, bool we, uint32_t wdata = 0,
                      uint8_t wstrb = 0xF)
{
    dut->stage_addr = addr;
    dut->stage_we = we;
    dut->stage_wdata = wdata;
    dut->stage_wstrb = wstrb;
    dut->stage_pend = 1;
    long held = 0;
    uint32_t got;
    for (;;)
    {
        dut->eval();
        bool taken = !dut->tb_mddr_stage_stall;
        got = dut->tb_mddr_stage_word;
        tick();
        if (taken || held == 100000)
            break;
        held++;
    }
    if (held > held_max)
        held_max = held;
    dut->stage_pend = 0;
    dut->eval();
    return got;
}

static uint32_t stage_read(uint32_t addr)
{
    return stage(addr, false);
}

static void stage_write(uint32_t addr, uint32_t v, uint8_t wstrb = 0xF)
{
    stage(addr, true, v, wstrb);
}

/* A line of the cache's, word 0 lowest. */
struct line_t
{
    uint32_t w[LINE_WORDS];
};

/* A line whose word i is base + i * step. */
static line_t line_of(uint32_t base, uint32_t step)
{
    line_t l;
    for (uint32_t i = 0; i < LINE_WORDS; i++)
        l.w[i] = base + i * step;
    return l;
}

/* Asks for line n as the cache does, until line_done. */
static void line_ask(uint32_t n, bool we, const line_t &l)
{
    dut->line_addr = n;
    dut->line_we = we;
    for (uint32_t i = 0; i < LINE_WORDS; i++)
        dut->line_wdata[i] = l.w[i];
    dut->line_pend = 1;
}

/* The cache's line, asked and seen through: pend held until line_done,
 * then dropped, and line_done seen to fall. */
static line_t line(uint32_t n, bool we, const line_t &l = {})
{
    line_ask(n, we, l);
    long guard = 0;
    while (!dut->tb_mddr_line_done && guard++ < 100000)
        tick();
    dut->line_pend = 0;
    line_t got;
    for (uint32_t i = 0; i < LINE_WORDS; i++)
        got.w[i] = dut->tb_mddr_line_rdata[i];
    tick();
    guard = 0;
    while (dut->tb_mddr_line_done && guard++ < 100)
        tick();
    return got;
}

/* The boot loader's halfword at halfword address a, held until taken.
 * Returns the clocks it waited. */
static long boot_write(uint32_t a, uint16_t v)
{
    dut->x_addr = a;
    dut->x_data = v;
    dut->x_avail = 1;
    long held = 0;
    for (;;)
    {
        dut->eval();
        bool taken = dut->tb_mddr_x_take;
        tick();
        if (taken)
            break;
        held++;
    }
    dut->x_avail = 0;
    dut->eval();
    return held;
}

static void put32(uint32_t a, uint32_t v)
{
    uint8_t b[4];
    memcpy(b, &v, 4);
    ddr.write(a, std::vector<uint8_t>(b, b + 4));
}

static uint32_t get32(uint32_t a)
{
    uint32_t v;
    memcpy(&v, ddr.read(a, 4).data(), 4);
    return v;
}

/* Runs until the port has nothing on its way. */
static void drain()
{
    long guard = 0;
    while (!dut->tb_mddr_idle && guard++ < 1000)
        tick();
    ticks(2);
}

/* Words and bytes land where their byte enables say, and nothing else of
 * their 64-bit word changes. */
UTEST(mddr, window_6_writes_land_with_their_byte_enables)
{
    reset_bench();
    for (uint32_t i = 0; i < 16; i++)
        ddr.dcon_put(i, 0xEE);
    dc_write(0x0, 0x44332211u);
    dc_write(0x4, 0x000000AAu, 0x1);
    dc_write(0x8, 0xBBBB0000u, 0xC);
    dc_write(0xC, 0x00CC0000u, 0x4);
    /* The last is posted, and the DDR3 takes it a while on. */
    drain();
    const uint8_t want[16] = {0x11, 0x22, 0x33, 0x44, 0xAA, 0xEE, 0xEE, 0xEE,
                              0xEE, 0xEE, 0xBB, 0xBB, 0xEE, 0xEE, 0xCC, 0xEE};
    for (int i = 0; i < 16; i++)
        EXPECT_EQ(ddr.dcon_byte(i), want[i]);
    ASSERT_EQ(ddr.dcon_writes, 4L);
    ASSERT_EQ(ddr.writes, 0L);
    ASSERT_GUARDS();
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
    ASSERT_GUARDS();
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
    ASSERT_FALSE((bool)dut->tb_mddr_stall);
    tick();
    /* The next, at once: held until the first is taken. */
    dut->host_wdata = 0x22222222u;
    long held = 0;
    for (;;)
    {
        dut->eval();
        bool taken = !dut->tb_mddr_stall;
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
    ASSERT_GUARDS();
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
        ASSERT_GUARDS();
    }
}

/* A line the cache writes is a write of each of the DDR3's words in it,
 * never a burst (mister_ddr), in order, every byte enable set, and done
 * for the cache as mister_ddr takes it. */
UTEST(mddr, a_line_write_is_a_write_of_each_word)
{
    reset_bench();
    const uint32_t n = 0x2A0;
    line_t l = line_of(0x11111111u, 0x11111111u);
    line(n, true, l);
    drain();
    ASSERT_EQ(cmds.size(), (size_t)LINE_BEATS);
    for (uint32_t i = 0; i < LINE_BEATS; i++)
    {
        ASSERT_TRUE(cmds[i].we);
        ASSERT_EQ(cmds[i].beats, 1);
        ASSERT_EQ(cmds[i].be, 0xFF);
        ASSERT_EQ(cmds[i].addr, MEM_WORD + n * LINE_BEATS + i);
    }
    for (uint32_t i = 0; i < LINE_WORDS; i++)
        ASSERT_EQ(get32(MEM(n * LINE_BYTES + i * 4)), l.w[i]);
    ASSERT_EQ(ddr.writes, (long)LINE_BEATS);
    ASSERT_GUARDS();
}

/* With the DDR3 holding each command for random clocks, and its read
 * words coming late and with gaps, every line still goes out and comes
 * back whole: each word's write is held until the DDR3 takes it. */
UTEST(mddr, a_line_holds_through_busy_between_words)
{
    reset_bench();
    for (uint32_t n = 0; n < 64; n++)
    {
        line_t l = line_of(n * 0x01000193u, 0x9E3779B9u);
        line(n * 7, true, l);
        line_t got = line(n * 7, false);
        for (uint32_t i = 0; i < LINE_WORDS; i++)
            ASSERT_EQ(got.w[i], l.w[i]);
    }
    drain();
    ASSERT_GUARDS();
}

/* A staging write is one word of the DDR3, the strobes' bytes in the half
 * its address names, and nothing else of the word changes. */
UTEST(mddr, a_staging_write_lands_with_its_byte_enables)
{
    reset_bench();
    const uint32_t at = 0x01000000u;
    for (uint32_t i = 0; i < 16; i++)
        ddr.put(MEM(at + i), 0xEE);
    stage_write(at + 0x0, 0x44332211u);
    stage_write(at + 0x4, 0x000000AAu, 0x1);
    stage_write(at + 0x8, 0xBBBB0000u, 0xC);
    stage_write(at + 0xC, 0x00CC0000u, 0x4);
    drain();
    const uint8_t want[16] = {0x11, 0x22, 0x33, 0x44, 0xAA, 0xEE, 0xEE, 0xEE,
                              0xEE, 0xEE, 0xBB, 0xBB, 0xEE, 0xEE, 0xCC, 0xEE};
    for (int i = 0; i < 16; i++)
        EXPECT_EQ(ddr.byte(MEM(at + i)), want[i]);
    ASSERT_EQ(cmds.size(), (size_t)4);
    for (const cmd &c : cmds)
    {
        ASSERT_TRUE(c.we);
        ASSERT_EQ(c.beats, 1);
    }
    ASSERT_EQ(cmds[0].be, 0x0F);
    ASSERT_EQ(cmds[1].be, 0x10);
    ASSERT_EQ(cmds[2].be, 0x0C);
    ASSERT_EQ(cmds[3].be, 0x40);
    ASSERT_GUARDS();
}

/* A read after a write is given its bytes: from the look-ahead, which
 * takes the write's bytes, when the write is in its line, and from the
 * DDR3, after the write, when not. */
UTEST(mddr, a_staging_read_after_a_write_is_given_its_bytes)
{
    reset_bench();
    const uint32_t at = 0x01100000u;
    for (uint32_t i = 0; i < LINE_WORDS * 2; i++)
        put32(MEM(at + i * 4), 0x10101010u * i);
    ASSERT_EQ(stage_read(at), 0u);
    long reads = ddr.reads;
    stage_write(at + 4, 0xABCD0000u, 0xC);
    ASSERT_EQ(stage_read(at + 4), 0xABCD1010u);
    ASSERT_EQ(ddr.reads, reads);
    /* Another line, not the look-ahead's. */
    stage_write(at + LINE_BYTES, 0x55555555u);
    ASSERT_EQ(stage_read(at + LINE_BYTES), 0x55555555u);
    ASSERT_EQ(ddr.reads, reads + (long)LINE_BEATS);
    drain();
    ASSERT_EQ(get32(MEM(at + 4)), 0xABCD1010u);
    ASSERT_GUARDS();
}

/* A read fetches its aligned line, as long as the cache's, and the rest
 * of that line is served with no visit to the DDR3. */
UTEST(mddr, the_look_ahead_serves_the_rest_of_its_line)
{
    reset_bench();
    const uint32_t at = 0x00500000u;
    for (uint32_t i = 0; i < LINE_WORDS * 2; i++)
        put32(MEM(at + i * 4), 0xC0000000u + i);
    ASSERT_EQ(stage_read(at + 8), 0xC0000002u);
    ASSERT_EQ(cmds.size(), (size_t)1);
    ASSERT_EQ(cmds[0].beats, LINE_BEATS);
    ASSERT_EQ(cmds[0].addr, MEM_WORD + at / 8);
    for (uint32_t i = 0; i < LINE_WORDS; i++)
        ASSERT_EQ(stage_read(at + i * 4), 0xC0000000u + i);
    /* A byte's read gives its whole word. */
    ASSERT_EQ(stage_read(at + LINE_BYTES - 3), 0xC0000000u + LINE_WORDS - 1);
    ASSERT_EQ(cmds.size(), (size_t)1);
    ASSERT_EQ(stage_read(at + LINE_BYTES), 0xC0000000u + LINE_WORDS);
    ASSERT_EQ(cmds.size(), (size_t)2);
    ASSERT_GUARDS();
}

/* A write elsewhere leaves the look-ahead, so a copy that reads a word and
 * writes it on, as sw/ss.c's does, visits the DDR3 for a read only once
 * a line. */
UTEST(mddr, a_staging_write_elsewhere_keeps_the_look_ahead)
{
    reset_bench();
    const uint32_t src = 0x00080000u, dst = 0x00200000u, words = 256;
    for (uint32_t i = 0; i < words; i++)
        put32(MEM(src + i * 4), 0x5A000000u + i);
    for (uint32_t i = 0; i < words; i++)
        stage_write(dst + i * 4, stage_read(src + i * 4));
    drain();
    long reads = 0;
    for (const cmd &c : cmds)
        reads += !c.we;
    ASSERT_EQ(reads, (long)(words / LINE_WORDS));
    for (uint32_t i = 0; i < words; i++)
        ASSERT_EQ(get32(MEM(dst + i * 4)), 0x5A000000u + i);
    ASSERT_GUARDS();
}

/* Main writes the DDR3 between a Load ROM's two edges. The look-ahead
 * keeps a line until something drops it, and each edge, fence, does: a
 * line held, and a line on its way when the edge comes. */
UTEST(mddr, a_load_rom_drops_the_look_ahead)
{
    reset_bench();
    const uint32_t at = 0x08000000u;
    put32(MEM(at), 0x11111111u);
    ASSERT_EQ(stage_read(at), 0x11111111u);
    /* Main writes the slot: unseen until a fence. */
    put32(MEM(at), 0x22222222u);
    ASSERT_EQ(stage_read(at), 0x11111111u);
    dut->fence = 1;
    tick();
    dut->fence = 0;
    ASSERT_EQ(stage_read(at), 0x22222222u);

    /* A fence while the line is on its way: it is fetched again. */
    for (long lag = 0; lag < 20; lag++)
    {
        put32(MEM(at + 0x100), 0x30000000u + (uint32_t)lag);
        dut->stage_addr = at + 0x100;
        dut->stage_we = 0;
        dut->stage_pend = 1;
        ticks(lag + 1);
        put32(MEM(at + 0x100), 0x40000000u + (uint32_t)lag);
        dut->fence = 1;
        tick();
        dut->fence = 0;
        dut->stage_pend = 0;
        ASSERT_EQ(stage_read(at + 0x100), 0x40000000u + (uint32_t)lag);
        /* Out of the look-ahead's line again. */
        stage_read(at + 0x200);
    }
    ASSERT_GUARDS();
}

/* The soft CPU's reset cuts no burst the DDR3 has: a line write and a
 * line read under way when it falls run to their last word. The write's
 * words land, the read is never answered, and the next line the cache
 * asks for after the reset is the one it is given. */
UTEST(mddr, a_burst_in_flight_finishes_through_a_soft_cpu_reset)
{
    for (long lag = 0; lag < 24; lag++)
    {
        reset_bench();
            ddr.rng += (uint64_t)lag;
        line_t l = line_of(0xDEAD0000u, 1);
        for (uint32_t i = 0; i < LINE_WORDS; i++)
            put32(MEM(4 * LINE_BYTES + i * 4), 0xB0000000u + i);
        line_ask(0x10, true, l);
        ticks(1);
        dut->line_pend = 0;
        line_ask(0x4, false, {});
        ticks(lag);
        /* The reset, as the cache drops its line at it. */
        dut->rst_n = 0;
        dut->line_pend = 0;
        ticks(3);
        ASSERT_FALSE((bool)dut->tb_mddr_line_done);
        dut->rst_n = 1;
        for (uint32_t i = 0; i < LINE_WORDS; i++)
            put32(MEM(8 * LINE_BYTES + i * 4), 0xC0000000u + i);
        line_t got = line(0x8, false);
        for (uint32_t i = 0; i < LINE_WORDS; i++)
            ASSERT_EQ(got.w[i], 0xC0000000u + i);
        drain();
        for (uint32_t i = 0; i < LINE_WORDS; i++)
            ASSERT_EQ(get32(MEM(0x10 * LINE_BYTES + i * 4)), l.w[i]);
        ASSERT_GUARDS();
    }
}

/* A victim line the cache asks to write while the port is busy is not yet
 * mister_ddr's, so the soft CPU's reset drops it: it never reaches the
 * DDR3, before the boot loader's halfwords or after them. */
UTEST(mddr, a_victim_write_pending_at_reset_is_dropped)
{
    reset_bench();
    /* A window 6 read holds the port. */
    dut->host_addr = 0x40;
    dut->host_we = 0;
    dut->dc_stb = 1;
    tick();
    dut->dc_stb = 0;
    line_t stale = line_of(0xBAD0BAD0u, 0x00010001u);
    line_ask(0, true, stale);
    tick();
    ASSERT_FALSE((bool)dut->tb_mddr_line_done);
    /* The reset comes with the line still asked for. */
    dut->rst_n = 0;
    ticks(40);
    dut->line_pend = 0;
    for (uint32_t h = 0; h < 8; h++)
        boot_write(h, (uint16_t)(0x1100 * h + 0x0011));
    drain();
    dut->rst_n = 1;
    ticks(40);
    for (const cmd &c : cmds)
        ASSERT_FALSE(c.we && c.be == 0xFF && c.addr == MEM_WORD);
    for (uint32_t h = 0; h < 8; h++)
    {
        uint16_t v = (uint16_t)(ddr.byte(MEM(h * 2)) |
                                ddr.byte(MEM(h * 2 + 1)) << 8);
        ASSERT_EQ(v, (uint16_t)(0x1100 * h + 0x0011));
    }
    ASSERT_GUARDS();
}

/* While sys_top's RESET holds the port, nothing is asked of it: the
 * requests wait, and once RESET falls they go out and are answered. A
 * read the port has when RESET comes is answered as ever, whichever clock
 * it comes on, so nothing waits forever. All of it holds with the
 * terminator seeing RESET a clock before the core does, and a clock
 * after; then a read issued as the terminator takes the port is
 * swallowed, and asked for again once RESET falls. */
UTEST(mddr, nothing_issues_while_sys_reset_is_high)
{
    for (int skew : {-1, 0, 1})
    {
        reset_bench();
        ddr.reset_skew = skew;
        put32(MEM(0x00600000u), 0x600D600Du);
        for (uint32_t i = 0; i < LINE_WORDS; i++)
            put32(MEM(3 * LINE_BYTES + i * 4), 0xD0000000u + i);
        sys_reset = true;
        ticks(4);
        size_t before = cmds.size();
        /* Each kind of request, asked for under RESET. */
        dut->stage_addr = 0x00600000u;
        dut->stage_we = 0;
        dut->stage_pend = 1;
        dut->x_addr = 0x100;
        dut->x_data = 0x7777;
        dut->x_avail = 1;
        for (int i = 0; i < 200; i++)
        {
            tick();
            ASSERT_FALSE((bool)dut->tb_mddr_rd);
            ASSERT_FALSE((bool)dut->tb_mddr_we);
        }
        ASSERT_EQ(cmds.size(), before);
        sys_reset = false;
        long guard = 0;
        while (dut->x_avail && guard++ < 1000)
        {
            dut->eval();
            bool taken = dut->tb_mddr_x_take;
            tick();
            if (taken)
                dut->x_avail = 0;
        }
        ASSERT_EQ(stage_read(0x00600000u), 0x600D600Du);
        line_t got = line(0x3, false);
        for (uint32_t i = 0; i < LINE_WORDS; i++)
            ASSERT_EQ(got.w[i], 0xD0000000u + i);
        drain();
        ASSERT_EQ(ddr.byte(MEM(0x200)), 0x77);

        /* RESET on every clock of a read's way through the port. */
        for (long lag = 0; lag < 24; lag++)
        {
            dut->stage_addr = 0x00700000u + (uint32_t)lag * LINE_BYTES;
            dut->stage_we = 0;
            dut->stage_pend = 1;
            ticks(lag);
            sys_reset = true;
            ticks(RESET_CLOCKS);
            sys_reset = false;
            guard = 0;
            dut->eval();
            while (dut->tb_mddr_stage_stall && guard++ < 1000)
            {
                tick();
                dut->eval();
            }
            ASSERT_LT(guard, 1000L);
            tick();
            dut->stage_pend = 0;
            drain();
        }
        ASSERT_GUARDS();
    }
}

/* The DDR3's reads of the cache's line n, in cmds from index from. */
static long line_reads(uint32_t n, size_t from)
{
    long count = 0;
    for (size_t i = from; i < cmds.size(); i++)
        count += !cmds[i].we && cmds[i].addr == MEM_WORD + n * LINE_BEATS;
    return count;
}

/* A read issued on the clock the terminator takes the port, when it sees
 * RESET a clock before the core does, is swallowed and gets no words.
 * When the hold ends mister_ddr abandons it, and mister_mem asks afresh:
 * with the cache still asking, its line comes in; with the soft CPU in
 * reset, as the machine has it then, the next read is answered on its
 * first issue. RESET's rise is swept over the clocks around the read's
 * issue. */
UTEST(mddr, a_read_the_terminator_swallows_is_abandoned)
{
    const long T_RESET = 8;
    for (int skew : {-1, 0, 1})
    {
        long swallowed = 0;
        for (int in_reset = 0; in_reset < 2; in_reset++)
            for (long off = -6; off <= (in_reset ? 2 : 6); off++)
            {
                reset_bench();
                ddr.reset_skew = skew;
                for (uint32_t i = 0; i < LINE_WORDS; i++)
                {
                    put32(MEM(3 * LINE_BYTES + i * 4), 0xA0000000u + i);
                    put32(MEM(5 * LINE_BYTES + i * 4), 0xB0000000u + i);
                }
                for (long c = 0; c < T_RESET + RESET_CLOCKS + 8; c++)
                {
                    if (c == T_RESET + off)
                        line_ask(0x3, false, {});
                    if (c == T_RESET)
                        sys_reset = true;
                    /* mister_core's run falls a clock after its
                     * synchronizer shows RESET, and rises a clock after it
                     * shows RESET low, with mrst_n two clocks behind. */
                    if (in_reset && c == T_RESET + 3)
                    {
                        dut->rst_n = 0;
                        dut->line_pend = 0;
                    }
                    if (c == T_RESET + RESET_CLOCKS)
                        sys_reset = false;
                    if (c == T_RESET + RESET_CLOCKS + 6)
                        dut->rst_n = 1;
                    tick();
                }
                if (in_reset)
                {
                    size_t from = cmds.size();
                    line_t got = line(0x5, false);
                    for (uint32_t i = 0; i < LINE_WORDS; i++)
                        ASSERT_EQ(got.w[i], 0xB0000000u + i);
                    ASSERT_EQ(line_reads(0x5, 0), 1L);
                    ASSERT_GE(cmds.size(), from + 1);
                }
                else
                {
                    long guard = 0;
                    while (!dut->tb_mddr_line_done && guard++ < 1000)
                        tick();
                    ASSERT_TRUE((bool)dut->tb_mddr_line_done);
                    for (uint32_t i = 0; i < LINE_WORDS; i++)
                        ASSERT_EQ((uint32_t)dut->tb_mddr_line_rdata[i],
                                  0xA0000000u + i);
                    dut->line_pend = 0;
                    ASSERT_EQ(line_reads(0x3, 0), 1L + ddr.swallowed_rd);
                }
                drain();
                ASSERT_GUARDS();
                swallowed += ddr.swallowed_rd;
            }
        if (skew < 0)
            ASSERT_GT(swallowed, 0L);
        else
            ASSERT_EQ(swallowed, 0L);
    }
}

/* sys_top's RESET inside a line write, the DDR3 holding one of its words
 * as the terminator takes the port, each word in turn, RESET rising on
 * the clocks after the DDR3 first holds it, at every skew. The write is
 * lost from that word on, as every write the terminator meets is, but
 * the DDR3 is never left a word short: the port goes idle, the DDR3 has
 * no write half done, and the next read is answered.
 * catches: a write burst the terminator ends on a held last word, which
 * wedges the real port. */
UTEST(mddr, a_line_write_under_sys_reset_never_leaves_the_ddr3_short)
{
    for (int skew : {-1, 0, 1})
        for (uint32_t k = 0; k < LINE_BEATS; k++)
            for (long off = 0; off < 3; off++)
            {
                reset_bench();
                ddr.reset_skew = skew;
                ddr.slow_at = MEM_WORD + 2 * LINE_BEATS + k;
                ddr.slow_wait = 64;
                for (uint32_t i = 0; i < LINE_WORDS; i++)
                    put32(MEM(5 * LINE_BYTES + i * 4), 0xB0000000u + i);
                line_ask(0x2, true, line_of(0xDEAD0000u, 1));
                /* Until the DDR3 holds word k, a burst's or a write's. */
                long guard = 0;
                while (!(ddr.held > 0
                         && (ddr.wr_left > 0 ? ddr.wr_at
                                             : (uint32_t)dut->tb_mddr_addr)
                                == ddr.slow_at)
                       && guard++ < 1000)
                    tick();
                ASSERT_LT(guard, 1000L);
                ticks(off);
                sys_reset = true;
                ticks(3);
                dut->line_pend = 0;
                ticks(RESET_CLOCKS - 3);
                sys_reset = false;
                drain();
                ASSERT_TRUE((bool)dut->tb_mddr_idle);
                ASSERT_EQ(ddr.wr_left, 0);
                line_t got = line(0x5, false);
                for (uint32_t i = 0; i < LINE_WORDS; i++)
                    ASSERT_EQ(got.w[i], 0xB0000000u + i);
                drain();
                ASSERT_GUARDS();
            }
}

/* The boot loader's halfword is one word of the DDR3 with the two byte
 * enables of its half, at the soft CPU's address in its block. */
UTEST(mddr, the_boot_loader_writes_halfwords_with_byte_enables)
{
    reset_bench();
    for (uint32_t i = 0; i < 16; i++)
        ddr.put(MEM(0x1000 + i), 0xEE);
    for (uint32_t h = 0; h < 8; h++)
        boot_write(0x800 + h, (uint16_t)(0xA0A0 + h * 0x0101));
    drain();
    ASSERT_EQ(cmds.size(), (size_t)8);
    for (uint32_t h = 0; h < 8; h++)
    {
        ASSERT_TRUE(cmds[h].we);
        ASSERT_EQ(cmds[h].beats, 1);
        ASSERT_EQ(cmds[h].addr, MEM_WORD + (0x1000 + h * 2) / 8);
        ASSERT_EQ(cmds[h].be, (uint8_t)(3u << (2 * (h & 3))));
        ASSERT_EQ(ddr.byte(MEM(0x1000 + h * 2)), (uint8_t)(0xA0 + h));
        ASSERT_EQ(ddr.byte(MEM(0x1000 + h * 2 + 1)), (uint8_t)(0xA0 + h));
    }
    ASSERT_GUARDS();
}

/* The boot loader's halfword waits, and with it ioctl_wait, while the port
 * is busy, and is taken when the port is free. */
UTEST(mddr, the_boot_loader_holds_ioctl_wait_until_taken)
{
    reset_bench();
    /* A window 6 read holds the port. */
    dut->host_addr = 0x40;
    dut->host_we = 0;
    dut->dc_stb = 1;
    tick();
    dut->dc_stb = 0;
    long held = boot_write(0x10, 0x1234);
    ASSERT_GE(held, (long)(tb_mainss::WAIT + tb_mainss::READ_LAG));
    /* And with the port free, at once. */
    drain();
    ASSERT_EQ(boot_write(0x11, 0x5678), 0L);
    /* Behind a posted write, until the DDR3 takes it. */
    ASSERT_GE(boot_write(0x12, 0x9ABC), (long)tb_mainss::WAIT);
    drain();
    ASSERT_EQ(ddr.byte(MEM(0x20)), 0x34);
    ASSERT_EQ(ddr.byte(MEM(0x23)), 0x56);
    ASSERT_EQ(ddr.byte(MEM(0x24)), 0xBC);
    ASSERT_GUARDS();
}

/* A posted write goes out before the read asked for after it, so the read
 * is given what was written, whichever client wrote and reads. */
UTEST(mddr, a_posted_write_goes_before_the_next_read)
{
    reset_bench();
    for (uint32_t i = 0; i < 16; i++)
    {
        const uint32_t at = 0x00010000u + i * 0x40;
        stage_write(at, 0x70000000u + i);
        ASSERT_EQ(stage_read(at), 0x70000000u + i);
        dc_write(i * 8, 0x80000000u + i);
        ASSERT_EQ(dc_read(i * 8), 0x80000000u + i);
        boot_write((0x00020000u + i * 0x40) / 2, (uint16_t)(0x9000 + i));
        ASSERT_EQ(stage_read(0x00020000u + i * 0x40) & 0xFFFFu, 0x9000u + i);
    }
    for (size_t i = 1; i < cmds.size(); i++)
        if (!cmds[i].we)
            ASSERT_TRUE(cmds[i - 1].we);
    ASSERT_GUARDS();
}

/* The soft CPU's address 0 is MEM_BASE, for the cache's lines, the staging
 * store and the boot loader alike, and the staging store goes on past the
 * cache's window into the rest of the core's DDR3. */
UTEST(mddr, the_soft_cpu_block_is_at_mem_base)
{
    reset_bench();
    line(0, false);
    stage_read(0);
    stage_read(0x00080000u);
    stage_read(0x10000000u - LINE_BYTES);
    boot_write(0, 0);
    drain();
    ASSERT_EQ(cmds.size(), (size_t)5);
    ASSERT_EQ(cmds[0].addr, MEM_WORD);
    ASSERT_EQ(cmds[1].addr, MEM_WORD);
    ASSERT_EQ(cmds[2].addr, MEM_WORD + 0x00080000u / 8);
    ASSERT_EQ(cmds[3].addr, MEM_WORD + (0x10000000u - LINE_BYTES) / 8);
    ASSERT_EQ(cmds[3].addr * 8u + LINE_BYTES, MISTER_DDR_END);
    ASSERT_EQ(cmds[4].addr, MEM_WORD);
    ASSERT_GUARDS();
}

UTEST_MAIN();
