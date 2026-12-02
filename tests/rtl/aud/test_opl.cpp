/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * opl.sv against opl.c in lockstep, on scripts of tests/host/emu and on
 * bursts, maps and drop reads: every write, map and drop read goes to both
 * in the same sample interval, and every sample is compared, as are the
 * queue's count, the credit and the late half before each one. test_opl.c
 * holds opl.c to YM3812-LLE, nukeykt's model of the die.
 */

#include "Vopl.h"
#include "Vopl___024root.h"

#include "tb_shard.h"
#include "utest.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C"
{
#include "core/aud/opl.h"
#include "opl_script.h"
}

/* opl.sv's fstate. */
enum
{
    F_IDLE,
    F_CLEAR,
    F_LAG,
    F_POP
};
#define TICKS 1014

static Vopl *dut;
/* Every frame's opl_out, and the frames that have passed their pop. */
static std::vector<int16_t> outs;
static size_t frames;

static int fstate() { return dut->rootp->opl__DOT__fstate; }
static int tickctr() { return dut->rootp->opl__DOT__tickctr; }

/* The clock a frame pops on, after the clear when a pointer write came
 * before it. An event on an earlier clock is before that frame's sample,
 * and one on this clock or later after it. */
static bool at_pop() { return fstate() == F_POP && !dut->rootp->opl__DOT__rst_pend; }

static void tick()
{
    if (at_pop())
        frames++;
    dut->clk = 1;
    dut->eval();
    if (dut->opl_valid)
        outs.push_back((int16_t)dut->opl_out);
    dut->clk = 0;
    dut->eval();
    dut->q_we = 0;
    dut->xaddr_we = 0;
    dut->drops_take = 0;
    dut->sst_we = 0;
}

enum
{
    EV_WRITE,
    /* A write and a drop read on one clock. */
    EV_WRITE_DROPS,
    EV_MAP,
    EV_DROPS,
    /* Both drop counts set to NEAR_SAT. */
    EV_NEAR_SAT,
    /* Both envelope timers moved on by eg_skip steps. */
    EV_EG_SKIP
};
#define NEAR_SAT 0x7FFFFFF0u

struct opl_ev
{
    uint32_t n;
    int kind;
    uint16_t word;
    uint8_t val;
    /* The tickctr the event lands on, or -1 for the next clock. */
    int clk;
};

static char why[640];
/* The loudest sample of the last lockstep. */
static int peak;
static std::vector<opl_ev> evs;
static uint32_t eg_skip;

static void ev_map(uint32_t n, uint16_t word, int clk = -1) { evs.push_back({n, EV_MAP, word, 0, clk}); }
static void ev_write(uint32_t n, uint16_t addr, uint8_t val, int clk = -1)
{
    evs.push_back({n, EV_WRITE, addr, val, clk});
}
static void ev_write_drops(uint32_t n, uint16_t addr, uint8_t val, int clk = -1)
{
    evs.push_back({n, EV_WRITE_DROPS, addr, val, clk});
}
static void ev_drops(uint32_t n, int clk = -1) { evs.push_back({n, EV_DROPS, 0, 0, clk}); }
static void ev_near_sat(uint32_t n) { evs.push_back({n, EV_NEAR_SAT, 0, 0, -1}); }

static uint32_t rs = 1;
static uint32_t rnd()
{
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return rs;
}
static int rr(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }

/* A script's pushes to 256 bytes starting at page * 257, so that only
 * page 0 starts a page, mapped before sample 0, with the drops read every
 * 1000 samples and at the end. */
static void ev_script(const opl_script_t *s, uint8_t page)
{
    const uint16_t at = (uint16_t)(page << 8 | page);
    evs.clear();
    ev_map(0, at);
    size_t i = 0;
    for (uint32_t n = 0; n < s->samples; n++)
    {
        for (; i < s->count && s->w[i].n == n; i++)
            ev_write(n, (uint16_t)(at + s->w[i].reg), s->w[i].val);
        if (n % 1000 == 999 || n + 1 == s->samples)
            ev_drops(n);
    }
}

/* The envelope timer moved on by eg_skip steps, which take 2 * eg_skip
 * samples: in opl.sv by a write of savestate word 4 on the next clock, and
 * in opl.c by a load of its savestate with the timer changed. A skip of
 * whole 2^13 steps leaves the timer's low bits, and all the step words
 * derive from them, as they were. opl.c's state holds the timer
 * big-endian, and in lockstep it is opl.sv's or the step after it, so it
 * is the one word that holds either. */
static const char *eg_skip_both(uint32_t n)
{
    auto *r = dut->rootp;
    const uint32_t egt = r->opl__DOT__egt;
    if (eg_skip % 0x2000 || egt + 1 + eg_skip > 0x3FFFF)
    {
        snprintf(why, sizeof why, "sample %u: the timer at %05X cannot skip %u", (unsigned)n,
                 (unsigned)egt, (unsigned)eg_skip);
        return why;
    }
    dut->sst_addr = 0x784;
    dut->sst_wdata = (uint32_t)r->opl__DOT__eglow << 24 | (uint32_t)r->opl__DOT__egshift << 20 |
                     (uint32_t)r->opl__DOT__sub << 19 | (uint32_t)r->opl__DOT__egc << 18 |
                     (egt + eg_skip);
    dut->sst_we = 1;

    static uint8_t blob[1024];
    if (opl_sst.size > sizeof blob)
        return "opl.c's savestate is larger than the bench's";
    sst_cursor_t c = {blob, blob + opl_sst.size, false, NULL};
    opl_sst.save(&c, 0);
    if (!sst_ok(&c))
        return "opl.c's savestate failed";
    uint8_t *at = NULL;
    for (uint8_t *p = blob; p + 4 <= blob + opl_sst.size; p++)
    {
        const uint32_t v = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        if (v == egt || v == egt + 1)
        {
            if (at)
                return "opl.c's envelope timer is not one word";
            at = p;
        }
    }
    if (!at)
        return "opl.c's envelope timer is not found";
    const uint32_t t =
        ((uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3]) + eg_skip;
    at[0] = (uint8_t)(t >> 24);
    at[1] = (uint8_t)(t >> 16);
    at[2] = (uint8_t)(t >> 8);
    at[3] = (uint8_t)t;
    c = {blob, blob + opl_sst.size, false, NULL};
    if (!opl_sst.load(&c, 0) || !sst_ok(&c))
        return "opl.c refused its envelope timer";
    return NULL;
}

/* Puts e on the inputs for the next clock, and gives it to opl.c. */
static const char *inject(const opl_ev &e, uint16_t *at, uint32_t n)
{
    if (e.kind == EV_DROPS || e.kind == EV_WRITE_DROPS)
    {
        const uint32_t r = dut->opl_drops, c = opl_take_drops();
        dut->drops_take = 1;
        if (r != c)
        {
            snprintf(why, sizeof why, "sample %u: opl.sv dropped %u, opl.c %u", (unsigned)n, (unsigned)r,
                     (unsigned)c);
            return why;
        }
    }
    if (e.kind == EV_WRITE || e.kind == EV_WRITE_DROPS)
    {
        dut->q_we = 1;
        dut->q_addr = e.word;
        dut->q_val = e.val;
        if (*at != 0xFFFF && (uint16_t)(e.word - *at) < OPL_REGS_SIZE)
            opl_push((uint8_t)(e.word - *at), e.val);
    }
    else if (e.kind == EV_MAP)
    {
        dut->xaddr_we = 1;
        dut->xaddr_wdata = e.word;
        opl_map(e.word);
        *at = e.word;
    }
    else if (e.kind == EV_NEAR_SAT)
    {
        dut->rootp->opl_drops = NEAR_SAT;
        opl_queue.drops = NEAR_SAT;
    }
    else if (e.kind == EV_EG_SKIP)
        return eg_skip_both(n);
    return NULL;
}

/* NULL when opl.sv and opl.c agree on every sample of evs, else the first
 * disagreement. Events whose sample interval closes before they are all
 * out spill into the next interval on both sides alike. With jitter, the
 * first event of each interval waits up to that many clocks, so the
 * events land on any clock of the frame. */
static const char *lockstep(uint32_t samples, uint32_t jitter)
{
    long guard = 0;
    while (!at_pop() && guard++ < 4 * TICKS)
        tick();
    tick();
    uint16_t at = 0xFFFF;
    std::vector<int16_t> want(samples);
    std::vector<size_t> frame(samples);
    size_t i = 0;
    for (uint32_t n = 0; n < samples; n++)
    {
        uint32_t wait = jitter ? rnd() % jitter : 0;
        while (i < evs.size() && evs[i].n <= n)
        {
            const opl_ev &e = evs[i];
            while (!at_pop() && (e.clk >= 0 ? tickctr() != e.clk : wait > 0))
            {
                if (e.clk < 0)
                    wait--;
                tick();
            }
            if (at_pop())
                break;
            i++;
            if (const char *r = inject(e, &at, n))
                return r;
            tick();
        }
        guard = 0;
        while (!at_pop() && guard++ < 4 * TICKS)
            tick();
        if (guard >= 4 * TICKS)
            return "no frame reached its pop";
        frame[n] = frames;
        /* An event due on the pop's own clock is after the sample, but a
         * write with the queue full goes before it, where the full queue
         * drops it as opl.sv does; one the engine ignores lands alike. */
        bool due = i < evs.size() && evs[i].n <= n + 1 && evs[i].clk == tickctr();
        if (due && (evs[i].kind == EV_WRITE || evs[i].kind == EV_WRITE_DROPS)
            && dut->rootp->opl__DOT__q_len == OPL_QUEUE_SIZE)
        {
            if (const char *r = inject(evs[i++], &at, n))
                return r;
            due = false;
        }
        if (at == 0xFFFF)
            want[n] = 0;
        else
        {
            uint32_t credit;
            bool late;
            opl_pace_get(&credit, &late);
            const unsigned rq = dut->rootp->opl__DOT__q_len;
            const unsigned rc = dut->rootp->opl__DOT__credit * 24u;
            const bool rl = dut->rootp->opl__DOT__late;
            if (rq != RING_LEN(&opl_queue.ring) || rc != credit || rl != late)
            {
                snprintf(why, sizeof why,
                         "before sample %u: opl.sv queue %u credit %u late %d, opl.c %u %u %d",
                         (unsigned)n, rq, rc, rl, (unsigned)RING_LEN(&opl_queue.ring), (unsigned)credit, late);
                return why;
            }
            want[n] = opl_sample();
        }
        if (due)
            if (const char *r = inject(evs[i++], &at, n + 1))
                return r;
        tick();
    }
    guard = 0;
    while (outs.size() <= frame[samples - 1] && guard++ < 4 * TICKS)
        tick();
    peak = 0;
    for (uint32_t n = 0; n < samples; n++)
    {
        const int16_t got = outs.at(frame[n]);
        if (std::abs(want[n]) > peak)
            peak = std::abs(want[n]);
        if (got == want[n])
            continue;
        int len = snprintf(why, sizeof why, "sample %u: opl.sv %d, opl.c %d; events up to it:",
                           (unsigned)n, got, want[n]);
        size_t last = 0;
        while (last < evs.size() && evs[last].n <= n)
            last++;
        for (size_t k = last > 8 ? last - 8 : 0; k < last && len < (int)sizeof why - 32; k++)
            len += snprintf(why + len, sizeof why - (size_t)len, " %u:%d:%04X=%02X@%d",
                            (unsigned)evs[k].n, evs[k].kind, evs[k].word, evs[k].val, evs[k].clk);
        return why;
    }
    return NULL;
}

/* lockstep, with the samples it compared reported. */
static const char *compare(uint32_t samples, uint32_t jitter = 0)
{
    const char *r = lockstep(samples, jitter);
    if (!r)
        fprintf(stderr, "  %u samples equal to opl.c, peak %d\n", (unsigned)samples, peak);
    return r;
}

static const char *script_free(opl_script_t *s, uint8_t page, uint32_t jitter = 0)
{
    ev_script(s, page);
    const uint32_t samples = s->samples;
    opl_script_free(s);
    return compare(samples, jitter);
}

#define ASSERT_OK(x)                              \
    do                                            \
    {                                             \
        const char *why_ = (x);                   \
        ASSERT_TRUE_MSG(!why_, why_ ? why_ : ""); \
    } while (0)

/* A script of tests/host/emu on page. */
#define SCRIPT(call, page)                \
    do                                    \
    {                                     \
        opl_script_t s = {};              \
        call;                             \
        ASSERT_OK(script_free(&s, page)); \
    } while (0)

UTEST(opl, power_on) { SCRIPT(opl_script_power_on(&s), 0x12); }
UTEST(opl, levels) { SCRIPT(opl_script_levels(&s), 0xF0); }

/* The envelope timer's wrap, which comes once in 2^19 samples: eg_wrap's
 * notes, the timer moved on to where the script has it some 28000 samples
 * before its end, and those samples, when the wrap comes amid its fastest
 * re-keys. test_opl.c holds the whole script to the die. */
UTEST(opl, eg_wrap)
{
    opl_script_t s = {};
    opl_script_eg_wrap(&s);
    const uint32_t lead = 4000;
    eg_skip = 31 * 0x2000;
    const uint32_t gone = 2 * eg_skip, from = lead + gone;
    evs.clear();
    ev_map(0, 0x1212);
    for (size_t i = 0; i < s.count; i++)
        if (s.w[i].n < lead)
            ev_write(s.w[i].n, (uint16_t)(0x1212 + s.w[i].reg), s.w[i].val);
    evs.push_back({lead, EV_EG_SKIP, 0, 0, -1});
    for (size_t i = 0; i < s.count; i++)
        if (s.w[i].n >= from)
            ev_write(s.w[i].n - gone, (uint16_t)(0x1212 + s.w[i].reg), s.w[i].val);
    const uint32_t samples = s.samples - gone;
    opl_script_free(&s);
    for (uint32_t n = 999; n < samples; n += 1000)
        ev_drops(n);
    std::stable_sort(evs.begin(), evs.end(),
                     [](const opl_ev &a, const opl_ev &b) { return a.n < b.n; });
    ASSERT_OK(compare(samples));
    /* The timer started past eg_skip, so it wrapped if it ends below. */
    ASSERT_LT((uint32_t)dut->rootp->opl__DOT__egt, eg_skip);
}

UTEST(opl, bursts_test_bits) { SCRIPT(opl_script_bursts(&s, 4, 30000, OPL_TEST_BITS), 0x12); }
UTEST(opl, flood) { SCRIPT(opl_script_flood(&s, 1), 0x12); }

/* Bursts and a flood landing on any clock of the frame: the tick, the view
 * copies and the pop's own clock among them. */
UTEST(opl, bursts_any_clock)
{
    rs = 0x2545F491;
    opl_script_t s = {};
    opl_script_bursts(&s, 5, 30000, 0);
    ASSERT_OK(script_free(&s, 0x12, TICKS));
}
/* 300 writes to one register before one sample: 44 drop. The pacing
 * rule's own cases follow: a channel 0 write's late half in a burst, a
 * run of channel 0-2 writes, and the aliases and C3-C5, which hold
 * nothing back. */
UTEST(opl, pacing)
{
    evs.clear();
    ev_map(0, 0x3000);
    for (int k = 0; k < 300; k++)
        ev_write(10, 0x3040, (uint8_t)k);
    ev_drops(10);
    for (int k = 0; k < 5; k++)
        ev_write(600, (uint16_t)(k == 2 ? 0x30A0 : 0x3041), (uint8_t)k);
    for (int k = 0; k < 7; k++)
        ev_write(700, (uint16_t)(k == 1 ? 0x30B0 : 0x3042), (uint8_t)k);
    static const uint8_t ch02[15] = {0xA0, 0xA1, 0xA2, 0xAE, 0xAF, 0xB0, 0xB1, 0xB2,
                                     0xBE, 0xBF, 0xC0, 0xC1, 0xC2, 0xCE, 0xCF};
    for (int k = 0; k < 15; k++)
        ev_write(800, (uint16_t)(0x3000 | ch02[k]), (uint8_t)(k | 0x20));
    for (int k = 0; k < 8; k++)
        ev_write(800, 0x3042, (uint8_t)k);
    static const uint8_t unheld[12] = {0xA9, 0xAA, 0xAB, 0xB9, 0xBA, 0xBB,
                                       0xC9, 0xCA, 0xCB, 0xC3, 0xC4, 0xC5};
    for (int k = 0; k < 19; k++)
        ev_write(900, (uint16_t)(0x3000 | (k % 3 ? unheld[k - k / 3 - 1] : 0x42)), (uint8_t)k);
    ev_drops(1999);
    ASSERT_OK(compare(2000));
}

/* The drop count saturates, a read on the clock of a drop returns the
 * count before it and leaves that drop counted, and a pointer write clears
 * it. Writes on the pop's own clock find the queue full or not. */
UTEST(opl, drop_count)
{
    evs.clear();
    ev_map(0, 0x3000);
    ev_near_sat(5);
    for (int k = 0; k < 300; k++)
        ev_write(10, 0x3040, (uint8_t)k);
    ev_drops(10);
    ev_drops(11);
    for (int k = 0; k < 300; k++)
        ev_write(400, 0x3041, (uint8_t)k);
    for (int k = 0; k < 6; k++)
        ev_write_drops(400, 0x3041, (uint8_t)k);
    ev_drops(401);
    for (uint32_t n = 402; n < 420; n++)
    {
        ev_write(n, 0x3041, (uint8_t)n);
        ev_write(n, 0x3041, (uint8_t)n);
        if (n & 1)
            ev_write(n, 0x3041, (uint8_t)n, 13);
        else
            ev_write_drops(n, 0x3041, (uint8_t)n, 13);
    }
    for (uint32_t n = 700; n < 720; n++)
        ev_write(n, 0x3043, (uint8_t)n, 13);
    ev_drops(721);
    for (int k = 0; k < 300; k++)
        ev_write(800, 0x3042, (uint8_t)k);
    ev_map(801, 0x3100);
    ev_drops(802);
    ASSERT_OK(compare(1200));
}

/* A note on channel c of page pg. */
static void ev_note(uint32_t n, uint16_t pg, int c)
{
    static const uint8_t mod[9] = {0, 1, 2, 8, 9, 10, 16, 17, 18};
    const int m = mod[c], k = m + 3;
    const int w[11][2] = {{0x20 + m, 0x01}, {0x20 + k, 0x01}, {0x40 + m, 0x10}, {0x40 + k, 0x00},
                          {0x60 + m, 0xF0}, {0x60 + k, 0xF0}, {0x80 + m, 0x77}, {0x80 + k, 0x77},
                          {0xC0 + c, 0x0E}, {0xA0 + c, 0x98}, {0xB0 + c, 0x31}};
    for (const auto &x : w)
        ev_write(n, (uint16_t)(pg | x[0]), (uint8_t)x[1]);
}

/* A pointer write lands on clock clk of the frame, with a channel 1 late
 * half applied the sample before, a write waiting and a channel 0 late half
 * behind it, then a note on the new page. Up to the pop, the tick and the
 * view copies included, it is before the sample; on the pop's clock or
 * later, after it. */
static const char *map_on(int clk, uint16_t to)
{
    evs.clear();
    ev_map(0, 0x1200);
    ev_note(1, 0x1200, 0);
    ev_note(1, 0x1200, 3);
    ev_write(599, 0x12A1, 0x44);
    ev_write(600, 0x124B, 0x3F);
    ev_write(600, 0x12A0, 0x55);
    ev_map(600, to, clk);
    if (to != 0xFFFF)
        ev_note(600, to, 1);
    ev_drops(1199);
    return compare(1200);
}
UTEST(opl, map_by_the_pop)
{
    static const int clks[] = {TICKS - 2, TICKS - 1, 0, 1, 6, 11, 12, 13, 14, 300};
    for (int c : clks)
    {
        ASSERT_OK(map_on(c, 0x3400));
        ASSERT_OK(map_on(c, 0x1200));
        ASSERT_OK(map_on(c, 0xFFFF));
    }
}

/* Parked from power-on: writes anywhere make no sound. */
UTEST(opl, silent_until_mapped)
{
    evs.clear();
    ev_map(0, 0xFFFF);
    static const uint8_t note[11][2] = {{0x20, 0x01}, {0x23, 0x01}, {0x40, 0x10}, {0x43, 0x00},
                                        {0x60, 0xF0}, {0x63, 0xF0}, {0x80, 0x77}, {0x83, 0x77},
                                        {0xC0, 0x0E}, {0xA0, 0x98}, {0xB0, 0x31}};
    for (int k = 0; k < 11; k++)
        ev_write(4, (uint16_t)(0x1200 | note[k][0]), note[k][1]);
    ASSERT_OK(compare(600));
    ASSERT_FALSE(dut->opl_enabled);
}

static const uint8_t opoff[18] = {0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 16, 17, 18, 19, 20, 21};
static int modoff(int c) { return opoff[(c / 3) * 6 + c % 3]; }

/* A loud patch on every slot, with every channel keyed. */
static void ev_all(uint16_t pg)
{
    ev_write(1, (uint16_t)(pg | 0x01), 0x20);
    for (int c = 0; c < 9; c++)
    {
        for (int i = 0; i < 2; i++)
        {
            const int off = modoff(c) + 3 * i;
            ev_write(1, (uint16_t)(pg | (0x20 + off)), (uint8_t)(rr(0, 3) << 6 | rr(0, 1) << 5 | rr(0, 1) << 4 | rr(0, 15)));
            ev_write(1, (uint16_t)(pg | (0x40 + off)), (uint8_t)(rr(0, 3) << 6 | (i ? rr(0, 8) : rr(0, 40))));
            ev_write(1, (uint16_t)(pg | (0x60 + off)), (uint8_t)(rr(8, 15) << 4 | rr(0, 15)));
            ev_write(1, (uint16_t)(pg | (0x80 + off)), (uint8_t)(rr(0, 15) << 4 | rr(0, 15)));
            ev_write(1, (uint16_t)(pg | (0xE0 + off)), (uint8_t)rr(0, 3));
        }
        ev_write(1, (uint16_t)(pg | (0xC0 + c)), (uint8_t)rr(0, 15));
        ev_write(1, (uint16_t)(pg | (0xA0 + c)), (uint8_t)rr(0, 255));
        ev_write(1, (uint16_t)(pg | (0xB0 + c)), (uint8_t)(0x20 | rr(0, 31)));
    }
}

/* Registers the engine takes, weighted toward the channels, their aliases
 * and BD, on any clock. */
static void ev_weighted(uint32_t seed, uint32_t samples)
{
    rs = seed * 2654435761u + 1;
    evs.clear();
    const uint16_t pg = 0x5600;
    ev_map(0, pg);
    ev_all(pg);
    static const uint8_t v01[10] = {0x00, 0x20, 0x08, 0x28, 0x80, 0xA0, 0x88, 0xA8, 0x25, 0xFF};
    static const uint8_t lat[6] = {0xAE, 0xAF, 0xBE, 0xBF, 0xCE, 0xCF};
    int bd = 0xC0;
    for (uint32_t n = 300; n < samples; n++)
    {
        const int r = rr(0, 999);
        const int k = r < 550 ? 0 : r < 900 ? 1 : r < 985 ? rr(2, 6) : r < 998 ? rr(10, 40) : rr(150, 300);
        for (int i = 0; i < k; i++)
        {
            const int c = rr(0, 8), off = modoff(c) + (rr(0, 1) ? 3 : 0);
            const int ch = rr(0, 3) ? c : c < 3 ? 9 + c : c;
            const int q = rr(0, 99);
            int reg, val = rr(0, 255);
            if (q < 3)
                reg = 0x01, val = v01[rr(0, 9)];
            else if (q < 6)
                reg = 0x08;
            else if (q < 18)
            {
                bd = (bd & 0xE0) | rr(0, 31);
                if (rr(0, 99) < 30)
                    bd ^= 0x20;
                if (rr(0, 99) < 15)
                    bd ^= 0xC0 & (int)rnd();
                reg = 0xBD, val = bd;
            }
            else if (q < 30)
                reg = 0xB0 + ch;
            else if (q < 40)
                reg = 0xA0 + ch;
            else if (q < 47)
                reg = 0xC0 + ch;
            else if (q < 50)
                reg = lat[rr(0, 5)];
            else
            {
                static const int grp[5] = {0x20, 0x40, 0x60, 0x80, 0xE0};
                reg = grp[(q - 50) / 10] + off;
            }
            ev_write(n, (uint16_t)(pg | reg), (uint8_t)val);
        }
        if (n % 1000 == 999)
            ev_drops(n);
    }
}

UTEST(opl, storm_weighted)
{
    ev_weighted(3, 30000);
    ASSERT_OK(compare(30000, TICKS));
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    if (tb_shard(argc, argv))
        return tb_shard_run(argc, argv);
    Verilated::commandArgs(argc, const_cast<char **>(argv));
    dut = new Vopl;
    dut->clk = 0;
    dut->xaddr_we = 0;
    dut->q_we = 0;
    dut->drops_take = 0;
    dut->eval();
    opl_reset();
    int rc = utest_main(argc, argv);
    dut->final();
    delete dut;
    return rc;
}
