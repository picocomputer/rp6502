/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "Vphi2.h"

#include "utest.h"

#include <vector>

static Vphi2 *dut;

static const int SYS_KHZ = 50400;

/* The four-clock multicycle in src/core/sys/wiring.sdc, on paths into
 * the 6502, and the calm clocks it rests on require consecutive enables
 * to be at least six system clocks apart. */
static const int MIN_GAP = 6;

/* Each enable comes this many clocks after the accumulator crosses, so a
 * second's count runs that much longer. */
static const int AHEAD = 4;

struct result
{
    long pulses;
    int shortest_gap;
    bool ever_consecutive;
};

static result run_khz(int khz, int sys_clocks)
{
    delete dut;
    dut = new Vphi2;
    dut->phi2_khz = khz;
    dut->clk = 0;
    dut->eval();

    result r = {0, 1 << 30, false};
    int gap = 0;
    bool prev = false;
    for (int i = 0; i < sys_clocks + AHEAD; i++)
    {
        dut->clk = 0;
        dut->eval();
        dut->clk = 1;
        dut->eval();
        gap++;
        if (dut->phi2_en)
        {
            if (prev)
                r.ever_consecutive = true;
            if (r.pulses && gap < r.shortest_gap)
                r.shortest_gap = gap;
            r.pulses++;
            gap = 0;
        }
        prev = dut->phi2_en;
    }
    return r;
}

/* The ends, either side of the round rates, rates that divide SYS_KHZ,
 * whose total lands on it exactly, and primes that share nothing with
 * it. */
UTEST(phi2, khz_rates_are_exact_100_to_8000)
{
    static const int probes[] = {
        100,  101,  127,  128,  251,  499,  500,  504,  997,  999,
        1000, 1001, 1009, 1234, 2048, 2520, 3989, 4095, 4096, 4097,
        4200, 5003, 5040, 6299, 6300, 6301, 7200, 7919, 7999, 8000,
    };
    for (int khz : probes)
    {
        result r = run_khz(khz, SYS_KHZ);
        ASSERT_EQ((long)khz, r.pulses);
    }
}

UTEST(phi2, never_two_clocks_running_and_never_tighter_than_the_sdc)
{
    static const int probes[] = {100, 101, 999, 1000, 4096, 7999, 8000};
    for (int khz : probes)
    {
        result r = run_khz(khz, SYS_KHZ / 8);
        ASSERT_FALSE(r.ever_consecutive);
        ASSERT_GE(r.shortest_gap, MIN_GAP);
        ASSERT_GE(r.shortest_gap, SYS_KHZ / 8000);
    }
}

/* A rate past SYS_KHZ / 6 runs at SYS_KHZ / 6. */
UTEST(phi2, a_rate_past_a_sixth_runs_at_a_sixth)
{
    static const int probes[] = {8401, 9000, 25200, 50400, 65535};
    for (int khz : probes)
    {
        result r = run_khz(khz, SYS_KHZ);
        ASSERT_EQ((long)(SYS_KHZ / 6), r.pulses);
        ASSERT_GE(r.shortest_gap, MIN_GAP);
    }
}

UTEST(phi2, stopped_when_asked_for_nothing)
{
    result r = run_khz(0, 10000);
    ASSERT_EQ(0L, r.pulses);
}

static void clock(Vphi2 *d)
{
    d->clk = 0;
    d->eval();
    d->clk = 1;
    d->eval();
}

/* The clocks of the first n enables at khz, held for len clocks from
 * clock at. */
static std::vector<long> steps(int khz, long n, long at, long len)
{
    Vphi2 d;
    d.phi2_khz = khz;
    std::vector<long> v;
    for (long i = 0; (long)v.size() < n; i++)
    {
        d.hold = i >= at && i < at + len;
        clock(&d);
        if (d.phi2_en)
            v.push_back(i);
    }
    return v;
}

UTEST(phi2, a_hold_moves_every_later_step_by_its_length)
{
    static const int probes[] = {1000, 7999, 8000};
    for (int khz : probes)
        for (long at = 100; at < 112; at++)
        {
            std::vector<long> ref = steps(khz, 40, 0, 0);
            std::vector<long> got = steps(khz, 40, at, 37);
            for (size_t i = 0; i < ref.size(); i++)
                ASSERT_EQ(ref[i] < at ? ref[i] : ref[i] + 37, got[i]);
        }
}

/* phi2_calm and phi2_calm_long say ahead which clocks the enable is on,
 * at every rate and through changes of rate on any clock. After clock k,
 * calm says there is no enable after clocks k + 1 to k + 3, and calm_long
 * none after k + 4 either. */
UTEST(phi2, calm_says_no_enable_is_near)
{
    Vphi2 d;
    uint32_t x = 0x2545F491u;
    std::vector<bool> en, calm, calm_long;
    d.phi2_khz = 8000;
    for (long i = 0; i < 400000; i++)
    {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        if ((x & 255) == 0)
            d.phi2_khz = (x >> 8) % 9000;
        clock(&d);
        en.push_back(d.phi2_en);
        calm.push_back(d.phi2_calm);
        calm_long.push_back(d.phi2_calm_long);
    }
    long calm_clocks = 0;
    for (size_t k = 0; k + 4 < en.size(); k++)
    {
        bool near = en[k + 1] || en[k + 2] || en[k + 3];
        ASSERT_EQ(!near, (bool)calm[k]);
        ASSERT_EQ(!near && !en[k + 4], (bool)calm_long[k]);
        calm_clocks += calm[k];
    }
    ASSERT_GT(calm_clocks, 0L);
}

/* The count read under a hold and jammed into another counter, held too
 * and out of step with it, makes that one step where the first does. The
 * hold starts on a calm_long clock, as wiring.sv starts it, so the count
 * is its accumulator and the pulse entering its line. */
UTEST(phi2, a_jammed_count_steps_where_it_was_read)
{
    for (long at = 200; at < 212; at++)
    {
        Vphi2 a, b;
        a.phi2_khz = 7999;
        b.phi2_khz = 1234;
        for (long i = 0; i < at || !a.phi2_calm_long; i++)
        {
            clock(&a);
            clock(&b);
        }
        b.phi2_khz = 7999;
        a.hold = b.hold = 1;
        clock(&a);
        clock(&b);
        b.st_jam = 1;
        b.st_jam_acc = a.phi2_acc;
        b.st_jam_pulse = a.phi2_cross;
        clock(&b);
        b.st_jam = 0;
        a.hold = b.hold = 0;
        for (int i = 0; i < 2000; i++)
        {
            clock(&a);
            clock(&b);
            ASSERT_EQ(a.phi2_en, b.phi2_en);
        }
    }
}

/* A jammed count no savestate could hold, with and without a pulse on
 * its way, at the fastest rate, never puts two enables closer than
 * MIN_GAP, the jammed pulse's included. */
UTEST(phi2, a_damaged_jam_keeps_enables_apart)
{
    for (int pulse = 0; pulse < 2; pulse++)
        for (long acc = 0; acc < 65536; acc += 97)
        {
            Vphi2 d;
            d.phi2_khz = SYS_KHZ / 6;
            d.hold = 1;
            clock(&d);
            d.st_jam = 1;
            d.st_jam_acc = (uint16_t)acc;
            d.st_jam_pulse = pulse;
            clock(&d);
            d.st_jam = 0;
            d.hold = 0;
            long last = -1000;
            for (long i = 0; i < 40; i++)
            {
                clock(&d);
                if (d.phi2_en)
                {
                    ASSERT_GE(i - last, (long)MIN_GAP);
                    last = i;
                }
            }
        }
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    dut = new Vphi2;
    int rc = utest_main(argc, argv);
    delete dut;
    return rc;
}
