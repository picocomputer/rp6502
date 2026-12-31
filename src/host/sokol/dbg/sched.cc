/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The work of the debug overlay, handed out by the frame (sched.h).
 */

#include "host/sokol/dbg/sched.h"

#include <cmath>
#include <vector>

/* A frame of the machine, in nanoseconds. */
#define FRAME_NS (1000000000ull / 60)
/* The frames of a round that has a place for every job. */
#define ROUND_FRAMES (60 / SCHED_ROUNDS_HZ)

/* The seconds that the average is of, that a fastest and a slowest stay, and
 * the time constant that they then sink with: a twentieth is left after
 * three of them. */
#define AVERAGE_S 1.0
#define HOLD_NS 1000000000ull
#define SINK_S (5.0 / 3.0)

void sched_meter_add(sched_meter_t *m, double ms, uint64_t now)
{
    if (!m->any)
    {
        m->any = true;
        m->average = m->fastest = m->slowest = ms;
        m->at = m->fastest_at = m->slowest_at = now;
        return;
    }
    const double dt = (double)(now - m->at) / 1e9;
    m->at = now;
    m->average += (ms - m->average) * (1.0 - std::exp(-dt / AVERAGE_S));
    const double sink = std::exp(-dt / SINK_S);
    if (ms >= m->slowest)
    {
        m->slowest = ms;
        m->slowest_at = now;
    }
    else if (now - m->slowest_at > HOLD_NS)
    {
        m->slowest = m->average + (m->slowest - m->average) * sink;
        if (m->slowest < ms)
            m->slowest = ms;
    }
    if (ms <= m->fastest)
    {
        m->fastest = ms;
        m->fastest_at = now;
    }
    else if (now - m->fastest_at > HOLD_NS)
    {
        m->fastest = m->average + (m->fastest - m->average) * sink;
        if (m->fastest > ms)
            m->fastest = ms;
    }
}

struct Job
{
    const char *title;
    void (*work)(void);
    bool on_screen; /* it said so when the overlay was drawn last */
    bool was;       /* and the time before, while the overlay is drawn */
    sched_meter_t meter;
};

static uint64_t (*g_clock)(void);
static void (*g_check)(void);
static std::vector<Job> g_jobs;
static sched_meter_t g_check_meter, g_draw_meter, g_engine_total, g_debug_total;
static sched_meter_t g_engine[SCHED_ENGINE_COUNT];
static uint64_t g_spent[SCHED_ENGINE_COUNT]; /* since the last frame */
static uint64_t g_debug_ns;                  /* the overlay's, in this frame */
static bool g_drawing;                       /* between sched_draw_begin and sched_drew */
static uint64_t g_inside_ns;                 /* the jobs' that ran while it was drawn */

/* The jobs of the round, in their order: -1 is the look for the overlays. */
static std::vector<int> g_round;
static unsigned g_round_frames; /* how many frames it has */
static unsigned g_at;           /* the frame of the round that comes next */

static uint64_t g_now;   /* of this frame */
static uint64_t g_due;   /* when a frame is due that the machine does not make */
static bool g_was_held;
static bool g_own;       /* the machine is not held and makes no frames: the overlay's are its own */
static bool g_everything; /* asked for */
static unsigned g_input;  /* the frames that the overlay is still drawn in */
static bool g_all, g_draw; /* this frame: every job, and the overlay */
static int g_job;          /* this frame's one job, or -2 for none */

void sched_reset(uint64_t (*clock)(void))
{
    g_clock = clock;
    g_check = nullptr;
    g_jobs.clear();
    g_round.clear();
    g_check_meter = g_draw_meter = g_engine_total = g_debug_total = {};
    for (int i = 0; i < SCHED_ENGINE_COUNT; i++)
    {
        g_engine[i] = {};
        g_spent[i] = 0;
    }
    g_debug_ns = g_inside_ns = g_now = g_due = 0;
    g_drawing = false;
    g_round_frames = g_at = g_input = 0;
    g_was_held = g_own = g_everything = g_all = g_draw = false;
    g_job = -2;
}

void sched_set_check(void (*work)(void)) { g_check = work; }

int sched_job(const char *title, void (*work)(void))
{
    g_jobs.push_back({title, work, false, false, {}});
    return (int)g_jobs.size() - 1;
}

/* Runs a job and takes its time. */
static void run(int job)
{
    const uint64_t t0 = g_clock();
    if (job < 0)
        g_check();
    else
        g_jobs[(size_t)job].work();
    const uint64_t t1 = g_clock();
    sched_meter_add(job < 0 ? &g_check_meter : &g_jobs[(size_t)job].meter, (double)(t1 - t0) / 1e6, t1);
    g_debug_ns += t1 - t0;
    if (g_drawing)
        g_inside_ns += t1 - t0;
}

void sched_on_screen(int job)
{
    Job &j = g_jobs[(size_t)job];
    j.on_screen = true;
    if (!j.was)
    {
        j.was = true;
        run(job);
    }
}

void sched_spent(sched_engine_t row, uint64_t ns) { g_spent[row] += ns; }

/* The jobs that there are now take their places in a round. */
static void round_begin(void)
{
    g_round.clear();
    for (size_t i = 0; i < g_jobs.size(); i++)
        if (g_jobs[i].on_screen)
            g_round.push_back((int)i);
    if (!g_round.empty() && g_check)
        g_round.insert(g_round.begin(), -1);
    const unsigned needs = (unsigned)g_round.size() * SCHED_GAP;
    g_round_frames = needs > ROUND_FRAMES ? needs : ROUND_FRAMES;
    g_at = 0;
}

bool sched_frame(uint64_t now, unsigned frames, bool held)
{
    /* The machine's frames are the overlay's. When it makes none the overlay
     * has its own, on time: at once when the machine is held, and otherwise
     * from when a frame of the machine's is a whole frame late. */
    bool frame = frames != 0;
    if (frame)
        g_own = false;
    else if (held)
        frame = !g_was_held || now + FRAME_NS / 4 >= g_due;
    else if (g_own)
        frame = now + FRAME_NS / 4 >= g_due;
    else if (now >= g_due + FRAME_NS)
        frame = g_own = true;
    if (!frame)
        return false;
    if (frames || now > g_due + FRAME_NS)
        g_due = now + FRAME_NS;
    else
        g_due += FRAME_NS;

    /* The times of the frame before, and of the frames the machine made
     * since. */
    if (g_now)
        sched_meter_add(&g_debug_total, (double)g_debug_ns / 1e6, now);
    g_debug_ns = 0;
    uint64_t engine = 0;
    for (int i = 0; i < SCHED_ENGINE_COUNT; i++)
    {
        const uint64_t ns = g_spent[i] / (frames ? frames : 1);
        sched_meter_add(&g_engine[i], (double)ns / 1e6, now);
        engine += ns;
        g_spent[i] = 0;
    }
    sched_meter_add(&g_engine_total, (double)engine / 1e6, now);
    g_now = now;

    g_all = g_everything || held || g_was_held;
    g_everything = false;
    g_was_held = held;
    if (g_at >= g_round_frames)
        round_begin();
    g_draw = g_all || g_at % SCHED_GAP == 0;
    g_job = -2;
    const unsigned place = g_at / SCHED_GAP;
    if (!g_all && g_at % SCHED_GAP == SCHED_GAP - 1 && place < g_round.size() &&
        (g_round[place] < 0 || g_jobs[(size_t)g_round[place]].on_screen))
        g_job = g_round[place];
    g_at++;
    if (g_input)
    {
        g_input--;
        g_draw = true;
    }
    return g_all || g_draw || g_job != -2;
}

void sched_everything(void) { g_everything = true; }

void sched_input(void)
{
    if (!g_input)
        g_everything = true;
    g_input = SCHED_INPUT_FRAMES;
}

void sched_work(void)
{
    if (g_everything)
    {
        g_everything = false;
        g_all = g_draw = true;
    }
    if (g_all)
    {
        bool any = false;
        for (const Job &j : g_jobs)
            any = any || j.on_screen;
        if (any && g_check)
            run(-1);
        for (size_t i = 0; i < g_jobs.size(); i++)
            if (g_jobs[i].on_screen)
                run((int)i);
    }
    else if (g_job != -2)
        run(g_job);
    g_job = -2;
}

bool sched_draws(void) { return g_draw; }

void sched_draw_begin(void)
{
    for (Job &j : g_jobs)
    {
        j.was = j.on_screen;
        j.on_screen = false;
    }
    g_drawing = true;
    g_inside_ns = 0;
}

void sched_drew(uint64_t ns)
{
    g_drawing = false;
    ns -= g_inside_ns;
    sched_meter_add(&g_draw_meter, (double)ns / 1e6, g_clock());
    g_debug_ns += ns;
}

const sched_meter_t *sched_engine_meter(sched_engine_t row) { return &g_engine[row]; }
const sched_meter_t *sched_engine_total(void) { return &g_engine_total; }
const sched_meter_t *sched_debug_total(void) { return &g_debug_total; }
const sched_meter_t *sched_draw_meter(void) { return &g_draw_meter; }
const sched_meter_t *sched_check_meter(void) { return &g_check_meter; }
int sched_job_count(void) { return (int)g_jobs.size(); }
const char *sched_job_title(int job) { return g_jobs[(size_t)job].title; }
bool sched_job_on_screen(int job) { return g_jobs[(size_t)job].on_screen; }
const sched_meter_t *sched_job_meter(int job) { return &g_jobs[(size_t)job].meter; }
unsigned sched_round_frames(void) { return g_round_frames; }
