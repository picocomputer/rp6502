/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * wiring.sdc's four-clock multicycle into the 6502, checked clock by
 * clock (tb_multicycle.h): everything the 6502 reads changes only on a
 * clock with no capture on the three edges after it. Each case has the
 * soft CPU, as the firmware does, change one kind of thing the 6502
 * reads, after a random wait each time, so its writes fall on every
 * clock of the enable's pattern, at the fastest rates and at rates that
 * share no period with the soft CPU's loop.
 */

#include "Vwiring.h"
#include "Vwiring___024root.h"

#include "tb_machine.h"
#include "tb_multicycle.h"
#include "tb_rv32.h"
#include "tb_stage.h"
#include "tb_shard.h"
#include "utest.h"

#include <cstdint>
#include <vector>

static Vwiring *dut;
static tb_multicycle mon;

/* The rates of the cases: the fastest, whose enables are six and seven
 * clocks apart, one that is exactly seven, and two that share no period
 * with anything. */
static const int RATES[] = {8000, 7200, 6301, 1234};

static tb_multicycle::sample sample_of(Vwiring *d)
{
    auto *r = d->rootp;
    tb_multicycle::sample s;
    s.en = r->wiring__DOT__phi2_en;
    s.pulse = r->wiring__DOT__phi2__DOT__phi2_pulse;
    s.resb = r->wiring__DOT__resb;
    s.held = r->wiring__DOT__held;
    s.sram_we = r->wiring__DOT__sram_b_we;
    s.st_jam = r->wiring__DOT__st_jam;
    for (int i = 0; i < 32; i++)
        s.state.push_back(r->wiring__DOT__ria__DOT__regs[i]);
    s.state.push_back(r->wiring__DOT__ria__DOT__irq_pending);
    s.state.push_back(r->wiring__DOT__ria__DOT__irq_enabled);
    s.state.push_back(r->wiring__DOT__ria__DOT__txf_wr);
    s.state.push_back(r->wiring__DOT__ria__DOT__txf_rd);
    s.state.push_back(r->wiring__DOT__ria__DOT__os_rx_valid);
    s.state.push_back(r->wiring__DOT__bus__DOT__hold);
    for (int i = 0; i < 5; i++)
        s.jam.push_back(r->wiring__DOT__jam_cpu[i]);
    return s;
}

static void watch_names()
{
    mon.names.clear();
    char buf[32];
    for (int i = 0; i < 32; i++)
    {
        snprintf(buf, sizeof buf, "$FF%02X's cell", 0xE0 + i);
        mon.names.push_back(buf);
    }
    for (const char *n : {"irq_pending", "irq_enabled", "txf_wr", "txf_rd",
                          "os_rx_valid", "the open bus"})
        mon.names.push_back(n);
}

static void tick()
{
    static const std::vector<uint8_t> none;
    tb_stage_tick(dut, none);
    tb_clock(dut);
    mon.step(sample_of(dut));
}

/* The 6502's loop at $0200, with the vectors in the RIA's window. */
static void load_6502(const std::vector<uint8_t> &loop)
{
    auto *r = dut->rootp;
    for (size_t i = 0; i < 0x10000; i++)
        r->wiring__DOT__sram__DOT__mem[i] = 0;
    for (size_t i = 0; i < loop.size(); i++)
        r->wiring__DOT__sram__DOT__mem[0x0200 + i] = loop[i];
    r->wiring__DOT__ria__DOT__regs[0x1C] = 0x00;
    r->wiring__DOT__ria__DOT__regs[0x1D] = 0x02;
}

/* lda $FFE0; lda $FFF0; lda $FFF4; lda $0300; sta $0301 and what the case
 * adds, then jmp $0200. */
static std::vector<uint8_t> loop_6502(const std::vector<uint8_t> &more)
{
    std::vector<uint8_t> v = {0xAD, 0xE0, 0xFF, 0xAD, 0xF0, 0xFF,
                              0xAD, 0xF4, 0xFF, 0xAD, 0x00, 0x03,
                              0x8D, 0x01, 0x03};
    v.insert(v.end(), more.begin(), more.end());
    v.insert(v.end(), {0x4C, 0x00, 0x02});
    return v;
}

/* The soft CPU sets the rate, then counts turns of its loop in the
 * staging store's first word. Each turn takes a step of the xorshift in
 * s0 and runs body. */
template <typename Body>
static prog_t soft_loop(int khz, uint32_t seed, Body body)
{
    prog_t p;
    p.li(A5, 0xF0000000u);
    p.li(T0, (uint32_t)khz);
    p.sw(T0, 0x0C, A5);
    p.li(S0, seed);
    p.li(A3, 0x60000000u);
    p.li(A4, 0);
    uint32_t at = p.here();
    p.xorshift(S0, T2);
    body(p);
    p.addi(A4, A4, 1);
    p.sw(A4, 0, A3);
    p.j_back(at);
    return p;
}

static void power_on(const prog_t &p, const std::vector<uint8_t> &loop,
                     bool resb = true)
{
    if (dut)
    {
        tb_free(dut);
    }
    dut = new Vwiring;
    mon = tb_multicycle{};
    watch_names();
    dut->clk_sys = 0;
    dut->rst_n = 0;
    dut->eval();
    tb_clock(dut);
    tb_clock(dut);
    tb_ram_clear();
    tb_stage_clear();
    for (size_t i = 0; i < p.w.size(); i++)
        tb_ram_put((uint32_t)i, p.w[i]);
    load_6502(loop);
    dut->rst_n = 1;
    dut->rootp->wiring__DOT__resb = resb;
}

static uint32_t turns() { return tb_stage_word({}, 0); }

/* Runs clocks and asks for no violation, the 6502 captures and at least
 * min_turns of the soft CPU's loop. */
#define RUN_CHECKED(clocks, min_turns)                                     \
    do                                                                     \
    {                                                                      \
        for (long i_ = 0; i_ < (clocks); i_++)                             \
            tick();                                                        \
        ASSERT_EQ(mon.violations, 0L);                                     \
        ASSERT_GT(mon.captures, 100L);                                     \
        ASSERT_GE(turns(), (uint32_t)(min_turns));                         \
    } while (0)

/* The monitor's own windows, on a made-up machine: a capture every six
 * clocks, and a byte that changes, or a write of the RAM that lands, at
 * each offset around one. A change three, two or one edge before a
 * capture is caught, and four before or on its edge is not; a write is
 * caught when a capture comes one to four edges after it. */
UTEST(multicycle, monitor)
{
    const long E = 60; /* a capture on edge E, and every 6 around it */
    for (long d = -6; d <= 1; d++)
    {
        tb_multicycle m;
        m.names = {"cell"};
        uint8_t v = 0;
        for (long n = 1; n <= 80; n++)
        {
            tb_multicycle::sample s = {};
            /* after edge n: a capture on edge n + 1 */
            s.en = (n + 1) % 6 == E % 6;
            s.pulse = s.en;
            s.resb = true;
            if (n == E + d)
                v++;
            s.state = {v};
            m.step(s);
        }
        bool want = d >= -3 && d <= -1;
        ASSERT_EQ(m.by_byte[0], want ? 1L : 0L);
    }
    for (long d = -6; d <= 1; d++)
    {
        tb_multicycle m;
        for (long n = 1; n <= 80; n++)
        {
            tb_multicycle::sample s = {};
            s.en = (n + 1) % 6 == E % 6;
            s.resb = true;
            /* strobed after edge n, the write lands on edge n + 1 */
            s.sram_we = n + 1 == E + d;
            s.state = {0};
            m.step(s);
        }
        bool want = d >= -4 && d <= -1;
        ASSERT_EQ(m.violations, want ? 1L : 0L);
    }
    /* A jam that rises on edge J and loads on J + 1 to J + 4, with a jam
     * word, or resb, changing on edge J + d: caught on the loads. */
    const long J = 20;
    for (int what = 0; what < 2; what++)
        for (long d = -1; d <= 6; d++)
        {
            tb_multicycle m;
            uint32_t w = 0;
            bool resb = true;
            for (long n = 1; n <= 40; n++)
            {
                tb_multicycle::sample s = {};
                s.held = true;
                s.st_jam = n >= J && n < J + 4;
                if (n == J + d)
                {
                    if (what)
                        resb = !resb;
                    else
                        w++;
                }
                s.resb = resb;
                s.jam = {w};
                s.state = {0};
                m.step(s);
            }
            bool want = d >= 1 && d <= 4;
            ASSERT_EQ(m.violations, want ? 1L : 0L);
        }
}

/* The soft CPU writes the byte the 6502 reads at $0300. */
UTEST(multicycle, ram)
{
    for (int khz : RATES)
    {
        prog_t p = soft_loop(khz, 0x1234567u + (uint32_t)khz, [](prog_t &q) {
            q.li(A0, 0x10000300u);
            q.wait_random(S0, T1, 15);
            q.sb(S0, 0, A0);
        });
        power_on(p, loop_6502({}));
        RUN_CHECKED(60000, 1000);
        ASSERT_GE(mon.sram_writes, 1000L);
    }
}

/* The soft CPU writes the API's return words, the interrupt word and
 * SIGINT, and takes SIGINT, as the firmware does. The interrupt stays
 * disabled. */
UTEST(multicycle, regs)
{
    for (int khz : RATES)
    {
        prog_t p = soft_loop(khz, 0x2345678u + (uint32_t)khz, [](prog_t &q) {
            q.li(A0, 0x20000000u);
            q.wait_random(S0, T1, 15);
            q.sw(S0, 5 * 4, A0);
            q.srli(T0, S0, 24);
            q.slli(T0, T0, 8);
            q.wait_random(S0, T1, 7);
            q.sw(T0, 17 * 4, A0);
            q.wait_random(S0, T1, 7);
            q.sw(X0, 27 * 4, A0);
            q.wait_random(S0, T1, 7);
            q.lw(T0, 27 * 4, A0);
        });
        power_on(p, loop_6502({}));
        RUN_CHECKED(60000, 400);
    }
}

/* The console: the 6502 sends whenever TX_READY says it may and reads
 * $FFE2, and the soft CPU takes from the queue, offers bytes and takes
 * back the one the 6502 has not read. */
UTEST(multicycle, console)
{
    /* bit $FFE0; bpl +3; sta $FFE1; lda $FFE2 */
    const std::vector<uint8_t> more = {0x2C, 0xE0, 0xFF, 0x10, 0x03, 0x8D,
                                       0xE1, 0xFF, 0xAD, 0xE2, 0xFF};
    for (int khz : RATES)
    {
        prog_t p = soft_loop(khz, 0x3456789u + (uint32_t)khz, [](prog_t &q) {
            q.li(A0, 0x20000000u);
            q.wait_random(S0, T1, 15);
            q.lw(T0, 16 * 4, A0);
            q.andi(T0, S0, 0xFF);
            q.wait_random(S0, T1, 7);
            q.sw(T0, 18 * 4, A0);
            q.wait_random(S0, T1, 15);
            q.lw(T0, 26 * 4, A0);
        });
        power_on(p, loop_6502(more));
        RUN_CHECKED(60000, 400);
    }
}

/* RW0 and RW1 at XRAM $0000, which the soft CPU writes: the RW engine's
 * background refresh lands the new byte in $FFE4's and $FFE8's cells, and
 * the 6502's write of RW0 restages it. */
UTEST(multicycle, rw)
{
    /* lda $FFE4; sta $FFE4; lda $FFE8 */
    const std::vector<uint8_t> more = {0xAD, 0xE4, 0xFF, 0x8D, 0xE4, 0xFF,
                                       0xAD, 0xE8, 0xFF};
    for (int khz : RATES)
    {
        prog_t p = soft_loop(khz, 0x456789Au + (uint32_t)khz, [](prog_t &q) {
            q.li(A0, 0x30000000u);
            q.wait_random(S0, T1, 15);
            q.sb(S0, 0, A0);
        });
        power_on(p, loop_6502(more));
        RUN_CHECKED(60000, 1000);
    }
}

/* vsync: the frame count, the pending bit and $FFF0's mirror. From the
 * start and once each vsync is past, the beam is put a line or two before
 * the next at a random pixel, so the vsyncs come some 4000 clocks apart and each falls
 * on its own clock of the enable's pattern. */
UTEST(multicycle, vsync)
{
    for (int khz : RATES)
    {
        prog_t p = soft_loop(khz, 0x56789ABu + (uint32_t)khz,
                             [](prog_t &q) { q.wait_random(S0, T1, 15); });
        power_on(p, loop_6502({}));
        auto *r = dut->rootp;
        uint8_t frames = r->wiring__DOT__ria__DOT__regs[3];
        uint32_t s = 0x9E3779B9u + (uint32_t)khz;
        for (long i = 0; i < 200000; i++)
        {
            tick();
            if (i == 0 || r->wiring__DOT__vid_v == 480)
            {
                s ^= s << 13;
                s ^= s >> 17;
                s ^= s << 5;
                r->wiring__DOT__vid_v = 477;
                r->wiring__DOT__vid_h = (uint16_t)(s % 800);
            }
        }
        ASSERT_EQ(mon.violations, 0L);
        ASSERT_GT(mon.captures, 100L);
        ASSERT_GE(turns(), (uint32_t)1000);
        ASSERT_GE((uint8_t)(r->wiring__DOT__ria__DOT__regs[3] - frames), 40);
    }
}

/* The savestate's hold, as the firmware takes it: hold, read every word,
 * jam them back, and let go. Right after the JAM, the soft CPU writes
 * another value to one of the 6502's JAM_DATA words, and in the second
 * case puts the 6502 into reset and lets it out, all of which waits out
 * the jam. The 6502 counts in $10 and runs on through it all; out of each
 * reset it needs some 1300 clocks at the slowest rate to reach the count,
 * which the second case waits after letting go. */
static void hold_start(int khz, uint32_t seed, bool resb)
{
    /* inc $10 */
    const std::vector<uint8_t> more = {0xE6, 0x10};
    prog_t p = soft_loop(khz, seed + (uint32_t)khz, [resb](prog_t &q) {
        q.wait_random(S0, T1, 63);
        q.hold();
        for (int k = 0; k < JAM_WORDS; k++)
        {
            q.li(T0, st_pick(k));
            q.sw(T0, 0x04, A0);
            q.lw(T1, 0x08, A0);
            q.sw(T1, 0x40 + k * 4, A0);
        }
        q.li(A1, 0x40000000u);
        q.li(T0, 1);
        q.sw(X0, 0x0C, A0);
        if (resb)
        {
            q.sb(X0, 0, A1);
            q.sb(T0, 0, A1);
        }
        else
            q.sw(S0, 0x40, A0);
        q.wait_random(S0, T1, 15);
        q.sw(X0, 0x00, A0);
        if (resb)
        {
            q.li(T0, 1000);
            uint32_t at = q.here();
            q.addi(T0, T0, -1);
            q.b_back(1, T0, X0, at);
        }
    });
    power_on(p, loop_6502(more));
}

#define HOLD_CASE(seed, resb, clocks)                                      \
    for (int khz : RATES)                                                  \
    {                                                                      \
        hold_start(khz, (seed), (resb));                                   \
        uint8_t was = dut->rootp->wiring__DOT__sram__DOT__mem[0x10];       \
        RUN_CHECKED((clocks), 20);                                         \
        ASSERT_NE(dut->rootp->wiring__DOT__sram__DOT__mem[0x10], was);     \
    }

UTEST(multicycle, hold) { HOLD_CASE(0x6789ABCu, false, 60000) }
UTEST(multicycle, hold_resb) { HOLD_CASE(0x6789ABDu, true, 200000) }

/* The soft CPU puts the 6502 into reset and lets it out, as a ROM's
 * launch does. */
UTEST(multicycle, resb)
{
    for (int khz : RATES)
    {
        prog_t p = soft_loop(khz, 0x789ABCDu + (uint32_t)khz, [](prog_t &q) {
            q.li(A0, 0x40000000u);
            q.wait_random(S0, T1, 63);
            q.sb(X0, 0, A0);
            q.li(T0, 1);
            q.wait_random(S0, T1, 15);
            q.sb(T0, 0, A0);
        });
        power_on(p, loop_6502({}), false);
        RUN_CHECKED(60000, 200);
    }
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    if (tb_shard(argc, argv))
        return tb_shard_run(argc, argv);
    Verilated::commandArgs(argc, const_cast<char **>(argv));
    int rc = utest_main(argc, argv);
    if (dut)
    {
        tb_free(dut);
    }
    return rc;
}
