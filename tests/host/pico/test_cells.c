/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The RIA's console terminal, which keeps its text in text cells: which
 * rows have something on them, for the clear line a program's end leaves. */

#include "core/aud/bel.h"
#include "core/com/com.h"
#include "core/term/grid.h"
#include "core/term/vterm.h"
#include "core/term/vterm_mouse.h"
#include "ria/sys/vga.h"
#include "utest.h"
#include <string.h>

/* The RIA's machine.h, which a host build cannot include. */
_Static_assert(TERM_MAX_HEIGHT == 32 && TERM_ALT_SCREEN == 1 && TERM_CELL_TEXT == 1,
               "the RIA's terminal");

/* The console with no VGA, the 80-column terminal, unless a test connects
 * one (ria/sys/vga.c). Its canvas is the console, so the 80 shows either
 * way. */
static bool connected;
bool vga_connected(void) { return connected; }
unsigned long vga_frame_count(void) { return 0; }
void com_reply(const char *s, size_t n) { (void)s, (void)n; }
/* The console's mouse is not in this test: what a program asks of it does
 * nothing. */
void vterm_mouse_track(int func, int col, int row, int first, int last)
{
    (void)func, (void)col, (void)row, (void)first, (void)last;
}
void vterm_mouse_locate(void) {}
void vterm_mouse_filter(void) {}
void draw_reset(void) {}

/* The jobs the terminal started, which ria/sys/vga.c holds the VGA's
 * console for. */
static unsigned jobs;
void draw_job_started(void) { jobs++; }

/* The bell's voice is the PSG's ninth, and register 6 is its gate
 * (core/aud/bel.c); the bell sounds while the gate is up. Its deadlines
 * never fall due, as the clock stands still. */
static uint8_t gate;
void aud_bel_put(unsigned i, uint8_t val)
{
    if (i == 6)
        gate = val;
}
uint64_t host_clock_us(void) { return 1; }

static void say(const char *s)
{
    while (*s)
        term_write(&vterm, (uint8_t)*s++);
}

/* The rows in use, as a string of a character a row: # in use, . clear. */
static const char *rows(int count)
{
    static char out[40];
    term_grid_t *g = vterm_get_shown(&vterm);
    for (int y = 0; y < count; y++)
        out[y] = screen_row_used(g->shown, (uint8_t)y) ? '#' : '.';
    out[count] = 0;
    return out;
}

static cell_t cells[VTERM_CELLS];

static void fresh(void)
{
    connected = false;
    vterm_init(cells);
    vterm_RIS();
}

UTEST(cells, a_row_written_is_in_use)
{
    fresh();
    ASSERT_STREQ(rows(6), "......");
    say("one\r\n\r\nthree");
    ASSERT_STREQ(rows(6), "#.#...");
    /* Spaces in the plain pen put nothing on a row. */
    say("\33[5;1H     ");
    ASSERT_STREQ(rows(6), "#.#...");
    /* A space in reverse, or underlined, or on a color, does. */
    say("\33[4;1H\33[7m \33[0m\33[5;1H\33[4m \33[0m\33[6;1H\33[41m \33[0m");
    ASSERT_STREQ(rows(6), "#.####");
}

/* Work on more than one row is a job at each size, which the RIA holds
 * the VGA's console for. Work on one row, and a line feed that turns the
 * ring at full width, are done at once and hold nothing. */
UTEST(cells, work_on_more_than_one_row_is_a_job)
{
    fresh();
    say("one\r\ntwo\r\nthree");
    jobs = 0;
    say("\33[2K\33[3;2H\33[P\33[99;1H\n");
    ASSERT_EQ(0u, jobs);
    say("\33[2J");
    ASSERT_EQ(2u, jobs);
    say("\33[1;1;9;9;1$r");
    ASSERT_EQ(4u, jobs);
    say("\33[3;9r\33[3;1H\33[2L\33[r");
    ASSERT_EQ(6u, jobs);
}

/* The bell is the VGA terminal's: with no VGA, the terminal the user sees
 * is another, which rings its own. */
UTEST(cells, a_bell_rings_only_with_a_vga)
{
    fresh();
    bel_reset();
    bel_init();
    say("\a");
    ASSERT_FALSE(gate);
    connected = true;
    say("\a");
    ASSERT_TRUE(gate);
    /* And none rings with the bell turned off. */
    bel_init();
    bel_set_term(false);
    say("\a");
    ASSERT_FALSE(gate);
    bel_reset();
    say("\a");
    ASSERT_TRUE(gate);
    bel_init();
}

UTEST_MAIN();
