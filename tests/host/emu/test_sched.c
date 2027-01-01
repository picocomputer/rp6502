/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* What hands out the debug overlay's work (host/sokol/dbg/sched.h): which
 * frames draw the overlay, which run a job, the three numbers of a time,
 * and whose each time is. */

#include "host/sokol/dbg/sched.h"
#include "utest.h"

#define FRAME_NS (1000000000ull / 60)
#define JOBS 14

static uint64_t t_ns;
static uint64_t t_clock(void) { return t_ns; }

static int t_id[JOBS];
static bool t_open[JOBS];
static int t_ran[JOBS], t_checked, t_in_frame;

static void t_work(int job)
{
    t_ran[job]++;
    t_in_frame++;
}
#define T_JOB(n) \
    static void t_job##n(void) { t_work(n); }
T_JOB(0) T_JOB(1) T_JOB(2) T_JOB(3) T_JOB(4) T_JOB(5) T_JOB(6)
T_JOB(7) T_JOB(8) T_JOB(9) T_JOB(10) T_JOB(11) T_JOB(12) T_JOB(13)
static void (*const t_jobs[JOBS])(void) = {t_job0, t_job1, t_job2, t_job3, t_job4, t_job5, t_job6,
                                           t_job7, t_job8, t_job9, t_job10, t_job11, t_job12, t_job13};
static void t_check(void)
{
    t_checked++;
    t_in_frame++;
}

/* As the overlay does it: the frame's jobs, and the windows that are open
 * say so when they are drawn. True when it drew. */
static bool t_overlay(void)
{
    sched_work();
    if (!sched_draws())
        return false;
    sched_draw_begin();
    for (int i = 0; i < JOBS; i++)
        if (t_open[i])
            sched_on_screen(t_id[i]);
    sched_drew(0);
    return true;
}

/* The first open windows of JOBS, drawn once. */
static void t_begin(int open)
{
    t_ns = 1000000000;
    sched_reset(t_clock);
    sched_set_check(t_check);
    for (int i = 0; i < JOBS; i++)
    {
        t_id[i] = sched_job("job", t_jobs[i]);
        t_open[i] = i < open;
    }
    sched_everything();
    sched_frame(t_ns, 1, false);
    t_overlay();
}

static void t_forget(void)
{
    for (int i = 0; i < JOBS; i++)
        t_ran[i] = 0;
    t_checked = 0;
}

/* catches: two jobs in a frame; a job in a frame that draws; a job left out
 * or run twice in a round; a round that does not grow with the jobs. */
UTEST(sched, a_frame_draws_or_runs_one_job_and_each_job_has_its_turn_in_a_round)
{
    static const int opens[] = {1, 3, 9, 10, JOBS};
    for (unsigned c = 0; c < sizeof opens / sizeof *opens; c++)
    {
        const int open = opens[c];
        t_begin(open);
        /* Into the first whole round of these windows. */
        for (int f = 0; f < 60 / SCHED_ROUNDS_HZ; f++)
        {
            t_ns += FRAME_NS;
            sched_frame(t_ns, 1, false);
            t_overlay();
        }
        const int round = (int)sched_round_frames();
        t_forget();
        int draws = 0;
        for (int f = 0; f < round * 5; f++)
        {
            t_ns += FRAME_NS;
            t_in_frame = 0;
            sched_frame(t_ns, 1, false);
            const bool drew = t_overlay();
            draws += drew;
            ASSERT_LE(t_in_frame, drew ? 0 : 1);
        }
        ASSERT_EQ(round * 5 / SCHED_GAP, draws);
        ASSERT_EQ(5, t_checked);
        for (int i = 0; i < JOBS; i++)
            ASSERT_EQ(i < open ? 5 : 0, t_ran[i]);
    }
}

/* catches: a window that was closed, or went behind a tab, still working;
 * one that comes on screen waiting a round for what it shows. */
UTEST(sched, a_window_works_only_while_it_is_on_screen_and_at_once_when_it_comes)
{
    t_begin(3);
    t_open[1] = false;
    t_open[5] = true;
    t_forget();
    for (int f = 0; f < 4; f++)
    {
        t_ns += FRAME_NS;
        sched_frame(t_ns, 1, false);
        t_overlay();
    }
    ASSERT_EQ(1, t_ran[5]);
    t_forget();
    for (int f = 0; f < 120; f++)
    {
        t_ns += FRAME_NS;
        sched_frame(t_ns, 1, false);
        t_overlay();
    }
    ASSERT_EQ(0, t_ran[1]);
    ASSERT_GE(t_ran[5], 5);
}

/* catches: a held machine's overlay at the rate of the display's callbacks,
 * or never drawn; values of a stopped program that are a round old; input
 * answered a frame in two. */
UTEST(sched, a_held_machine_and_an_input_have_everything_at_once)
{
    t_begin(4);
    t_forget();
    /* Held, with no frames of the machine's and 240 callbacks a second. */
    int frames = 0;
    for (int k = 0; k < 240; k++)
    {
        t_ns += 1000000000ull / 240;
        if (!sched_frame(t_ns, 0, true))
            continue;
        frames++;
        ASSERT_TRUE(t_overlay());
    }
    ASSERT_GE(frames, 59);
    ASSERT_LE(frames, 61);
    ASSERT_EQ(frames, t_checked);
    for (int i = 0; i < 4; i++)
        ASSERT_EQ(frames, t_ran[i]);
    /* Let go, and a few rounds on, an input. */
    for (int f = 0; f < 100; f++)
    {
        t_ns += FRAME_NS;
        sched_frame(t_ns, 1, false);
        t_overlay();
    }
    t_forget();
    sched_input();
    for (int f = 0; f < SCHED_INPUT_FRAMES; f++)
    {
        t_ns += FRAME_NS;
        t_in_frame = 0;
        ASSERT_TRUE(sched_frame(t_ns, 1, false));
        ASSERT_TRUE(t_overlay());
        ASSERT_EQ(f ? t_in_frame <= 1 : t_in_frame == 5, true);
    }
}

/* catches: a frame of the machine's that comes late taken for none, with a
 * frame of the overlay's own before it; an overlay that stands still with
 * a machine that has ended. */
UTEST(sched, the_overlay_has_frames_of_its_own_only_when_the_machine_makes_none)
{
    t_begin(2);
    /* A callback each millisecond, and a frame of the machine's every 30th:
     * each most of a frame late. The overlay is drawn in every other frame
     * that there is. */
    int draws = 0;
    for (int k = 1; k <= 3000; k++)
    {
        t_ns += 1000000;
        if (sched_frame(t_ns, k % 30 == 0, false))
            draws += t_overlay();
    }
    ASSERT_EQ(3000 / 30 / SCHED_GAP, draws);
    /* The machine ends: 60 frames in the second after, or one less. */
    draws = 0;
    for (int k = 0; k < 240; k++)
    {
        t_ns += 1000000000ull / 240;
        if (sched_frame(t_ns, 0, false))
            draws += t_overlay();
    }
    ASSERT_GE(draws, 59 / SCHED_GAP);
    ASSERT_LE(draws, 60 / SCHED_GAP);
}

/* catches: a slowest that never comes down, or comes down before it could
 * be read; an average that is the last time. */
UTEST(sched, a_meter_averages_a_second_and_holds_its_ends_before_they_sink)
{
    sched_meter_t m = {0};
    uint64_t at = 0;
    for (int f = 0; f < 600; f++)
        sched_meter_add(&m, f % 2 ? 1.5 : 0.5, at += FRAME_NS);
    ASSERT_NEAR(1.0, m.average, 0.02);
    ASSERT_NEAR(0.5, m.fastest, 0.001);
    ASSERT_NEAR(1.5, m.slowest, 0.001);
    sched_meter_add(&m, 9.0, at += FRAME_NS);
    sched_meter_add(&m, 0.1, at += FRAME_NS);
    ASSERT_EQ(9.0, m.slowest);
    ASSERT_EQ(0.1, m.fastest);
    for (int f = 0; f < 55; f++)
        sched_meter_add(&m, 1.0, at += FRAME_NS);
    ASSERT_EQ(9.0, m.slowest);
    ASSERT_EQ(0.1, m.fastest);
    for (int f = 0; f < 60; f++)
        sched_meter_add(&m, 1.0, at += FRAME_NS);
    ASSERT_LT(m.slowest, 8.0);
    ASSERT_GT(m.slowest, 3.0);
    ASSERT_GT(m.fastest, 0.2);
    for (int f = 0; f < 300; f++)
        sched_meter_add(&m, 1.0, at += FRAME_NS);
    ASSERT_NEAR(1.0, m.slowest, 0.5);
    ASSERT_NEAR(1.0, m.fastest, 0.05);
    ASSERT_NEAR(1.0, m.average, 0.01);
}

static void t_slow_job(void) { t_ns += 300000; }

/* catches: a window's drawing or its job counted twice or in no row, so
 * that the rows of the overlay are not the whole of it. */
UTEST(sched, the_times_of_the_windows_the_look_and_the_drawing_add_up)
{
    t_ns = 1000000000;
    sched_reset(t_clock);
    sched_set_check(t_check);
    const int works = sched_job("works", t_slow_job);
    uint64_t at = t_ns;
    for (int f = 0; f < 240; f++)
    {
        sched_frame(at += FRAME_NS, 1, false);
        t_ns = at;
        sched_work();
        if (!sched_draws())
            continue;
        const uint64_t t0 = t_ns;
        sched_draw_begin();
        sched_window_begin(sched_window("works"));
        t_ns += 200000;
        sched_on_screen(works);
        sched_window_end();
        sched_window_begin(sched_window("only drawn"));
        t_ns += 50000;
        sched_window_end();
        t_ns += 100000;
        sched_drew(t_ns - t0);
    }
    ASSERT_EQ(works, sched_window("works"));
    double sum = sched_draw_meter()->average + sched_check_meter()->average;
    for (int i = 0; i < sched_job_count(); i++)
        sum += sched_job_meter(i)->average;
    ASSERT_GT(sched_job_meter(sched_window("only drawn"))->average, 0.01);
    ASSERT_GT(sched_job_meter(works)->average, sched_job_meter(sched_window("only drawn"))->average * 4);
    ASSERT_NEAR(sched_debug_total()->average, sum, 0.0005);
}

UTEST_MAIN();
