/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * What hands out the work of the debug overlay, one piece in a frame of the
 * machine, and times it. A frame here is the machine's, 60 a second, and
 * never a callback of the host's display, which may come far more often.
 *
 * The overlay is drawn in the first of every SCHED_GAP frames. In the last
 * of them one job runs: a window works out what it shows, or the overlays of
 * the program are looked for in memory, once for every window. The jobs take
 * turns, and a round of them is a SCHED_ROUNDS_HZ th of a second, or longer
 * when there are more jobs than it has places for.
 *
 * A window has a job while it is on screen: it says so each time it is
 * drawn, and does its work when it is called. It never counts frames.
 *
 * A window's time is what drawing it took and what its job took, in each
 * frame, and so the times of the overlay add up to the whole of it.
 *
 * Everything is worked out in one frame, and the overlay drawn in it, when
 * the machine is held, when a program was loaded, and at the user's own
 * input to the overlay, during which the overlay is drawn in every frame. A
 * machine that is held makes no frames, and the overlay then has one each
 * 60th of a second.
 *
 * No ImGui here: tests/host/emu/test_sched.c runs it alone.
 */

#ifndef _HOST_SOKOL_DBG_SCHED_H_
#define _HOST_SOKOL_DBG_SCHED_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* How often each job comes around, in a second. */
#define SCHED_ROUNDS_HZ 3
/* The frames from one job to the next, and from one drawing of the overlay
 * to the next. */
#define SCHED_GAP 2
/* The frames that the overlay goes on being drawn in after an input. */
#define SCHED_INPUT_FRAMES 15

/* Three numbers of the times that something took, in milliseconds, and no
 * history. The average is of about the last second, the frames that it took
 * no time in included. The slowest is set by a time above it, stays a
 * second, and then sinks in about five to the average of the frames that it
 * took time in; the fastest is the same from below. */
typedef struct sched_meter_t
{
    double average, fastest, slowest;
    double working;                  /* the average without the frames of no time */
    uint64_t at;                     /* of the last frame, in nanoseconds */
    uint64_t worked_at;              /* of the last time */
    uint64_t fastest_at, slowest_at; /* when each was set */
    bool any;
} sched_meter_t;

void sched_meter_add(sched_meter_t *m, double ms, uint64_t now);

/* A frame that it took no time in. */
void sched_meter_idle(sched_meter_t *m, uint64_t now);

/* What the machine and the window spend apart from the overlay. */
typedef enum sched_engine_t
{
    SCHED_CPU,     /* the 6502 and the chips */
    SCHED_VIDEO,   /* the scanlines */
    SCHED_SOUND,   /* what the sound device asks for */
    SCHED_INPUT,   /* the window's events and what it tells the machine */
    SCHED_PRESENT, /* the frame to the display */
    SCHED_ENGINE_COUNT,
} sched_engine_t;

/* Forgets every job and every time. clock gives nanoseconds. */
void sched_reset(uint64_t (*clock)(void));

/* The look for the overlays of the program, which runs first in each round
 * while a window is on screen. */
void sched_set_check(void (*work)(void));

/* A window with something to work out. Gives its number. */
int sched_job(const char *title, void (*work)(void));

/* The number of the window with this title, which may have no job. */
int sched_window(const char *title);

/* Around the drawing of a window, which is its time; the work that it does
 * as it comes on screen is its job's. */
void sched_window_begin(int window);
void sched_window_end(void);

/* From a window, each time it is drawn and can be seen. One that was not on
 * screen when the overlay was drawn last does its work in this call. */
void sched_on_screen(int job);

/* Time that the machine or the window spent, for the frame it was in. */
void sched_spent(sched_engine_t row, uint64_t ns);

/* A callback of the display, at now. frames is how many frames the machine
 * made since the last one, and held whether a debugger holds it. False when
 * the overlay has nothing to do in this callback. */
bool sched_frame(uint64_t now, unsigned frames, bool held);

/* When the frame of the overlay's that is now began: what sched_frame was
 * last given that it took for a frame. */
uint64_t sched_frame_at(void);

/* Everything is worked out and the overlay is drawn: in this frame when
 * called before sched_work, and in the next one otherwise. */
void sched_everything(void);

/* The user did something to the overlay. */
void sched_input(void);

/* Runs the jobs of this frame, with the machine held. */
void sched_work(void);

/* Whether the overlay is drawn in this frame. */
bool sched_draws(void);

/* Before the windows are drawn: those that do not say they are on screen
 * from here on have no job. */
void sched_draw_begin(void);

/* After, with how long drawing the overlay took in this frame, the windows
 * and the work of those that came on screen in it included. */
void sched_drew(uint64_t ns);

/* The times, of every frame. A window's are of its drawing and its job
 * together, and the drawing's are of what is not a window's. */
const sched_meter_t *sched_engine_meter(sched_engine_t row);
const sched_meter_t *sched_engine_total(void);
const sched_meter_t *sched_debug_total(void);
const sched_meter_t *sched_draw_meter(void);
const sched_meter_t *sched_check_meter(void);
int sched_job_count(void);
const char *sched_job_title(int job);
bool sched_job_on_screen(int job); /* or drawn, when it has no job */
const sched_meter_t *sched_job_meter(int job);

/* How many frames a round has now. */
unsigned sched_round_frames(void);

#ifdef __cplusplus
}
#endif

#endif /* _HOST_SOKOL_DBG_SCHED_H_ */
