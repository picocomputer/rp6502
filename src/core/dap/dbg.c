/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * bus.c calls dbg_at_instruction on the opcode fetch cycle (W65C02_SYNC) of the
 * instruction at pc, so a stop leaves the registers in their pre-instruction
 * state. That fetch cycle has already run, so a resume continues into the rest
 * of the instruction rather than fetching it again, which is why a breakpoint
 * never re-triggers on itself.
 */

#include "core/dap/dbg.h"
#include "core/sys/sst.h"
#include <string.h>

static bool g_active;
static bool g_stopped;
static int g_stop_reason;
static uint16_t g_stop_pc;
static bool g_stop_at_entry;

static dbg_step_t g_step;
static uint8_t g_cur_sp;
static uint8_t g_stop_sp;
static int g_step_line; /* 0 = no line known at the step start */
static const char *g_step_file;
static uint8_t g_step_sp;

static bool g_pause_req;
static bool g_break_req;

static bool (*g_break_filter)(uint16_t pc);

static bool (*g_when)(uint16_t pc, bool runs);
static bool g_when_stopped;
static bool g_when_runs;
static void (*g_before_going)(void);

int dbg_watch_armed;
static bool (*g_data_filter)(uint16_t pc);
static bool g_data_pending;
static uint16_t g_data_addr;

static uint8_t g_bp[0x10000 / 8];

static void (*g_stopped_cb)(int reason, uint16_t pc);
static bool (*g_line_lookup)(uint16_t addr, const char **file, int *line);
static void (*g_watch_cb)(uint16_t addr, uint8_t val, bool is_write);


/* A debug session is the host's, so the savestate carries none of it. A load
 * while the debugger holds the machine leaves its stop PC stale until the
 * next SYNC. */
#define DBG_SST(X)                                          \
    X(SKIP, g_active)                                       \
    X(SKIP, g_stopped)                                      \
    X(SKIP, g_stop_reason)                                  \
    X(SKIP, g_stop_pc)                                      \
    X(SKIP, g_stop_at_entry)                                \
    X(SKIP, g_step)                                         \
    X(SKIP, g_cur_sp)                                       \
    X(SKIP, g_stop_sp)                                      \
    X(SKIP, g_step_line)                                    \
    X(SKIP, g_step_file)                                    \
    X(SKIP, g_step_sp)                                      \
    X(SKIP, g_pause_req)                                    \
    X(SKIP, g_break_req)                                    \
    X(SKIP, g_break_filter)                                 \
    X(SKIP, g_when)                                         \
    X(SKIP, g_when_stopped)                                 \
    X(SKIP, g_when_runs)                                    \
    X(SKIP, g_before_going)                                 \
    X(SKIP, dbg_watch_armed)                                \
    X(SKIP, g_data_filter)                                  \
    X(SKIP, g_data_pending)                                 \
    X(SKIP, g_data_addr)                                    \
    X(SKIP, g_bp)                                           \
    X(SKIP, g_stopped_cb)                                   \
    X(SKIP, g_line_lookup)                                  \
    X(SKIP, g_watch_cb)
SST_TABLE(dbg, DBG_SST)

void dbg_set_active(bool on) { g_active = on; }
bool dbg_is_active(void) { return g_active; }

void dbg_request_pause(void) { g_pause_req = !g_stopped || g_when_stopped; }
void dbg_request_break(void) { g_break_req = true; }

static inline bool bp_test(uint16_t a) { return (g_bp[a >> 3] >> (a & 7)) & 1u; }

void dbg_add_breakpoint(uint16_t a) { g_bp[a >> 3] |= (uint8_t)(1u << (a & 7)); }
void dbg_remove_breakpoint(uint16_t a) { g_bp[a >> 3] &= (uint8_t)~(1u << (a & 7)); }
void dbg_clear_breakpoints(void) { memset(g_bp, 0, sizeof g_bp); }
bool dbg_has_breakpoint(uint16_t a) { return bp_test(a); }

int dbg_breakpoints(uint16_t *out, int max)
{
    int n = 0;
    for (unsigned i = 0; i < sizeof g_bp; i++)
        for (int bit = 0; g_bp[i] && bit < 8; bit++)
            if ((g_bp[i] >> bit & 1) && n < max)
                out[n++] = (uint16_t)(i << 3 | bit);
    return n;
}

bool dbg_is_stopped(void) { return g_stopped; }
int dbg_stop_reason(void) { return g_stop_reason; }
uint16_t dbg_stop_pc(void) { return g_stop_pc; }
void dbg_stop_at_entry(void) { g_stop_at_entry = true; }

void dbg_note_stop(uint16_t pc)
{
    g_stopped = true;
    g_stop_reason = DBG_REASON_PAUSE;
    g_stop_pc = pc;
    g_stop_sp = g_cur_sp; /* a step issued after this stop reads it as its call depth */
    g_step = DBG_STEP_NONE;
    g_pause_req = false;
    g_when_stopped = false;
}

void dbg_note_pc(uint16_t pc)
{
    g_stop_pc = pc;
    g_when_runs = true;
}

void dbg_stop_when(bool (*cb)(uint16_t pc, bool runs)) { g_when = cb; }
bool dbg_stopped_when(void) { return g_stopped && g_when_stopped; }

void dbg_set_stopped_cb(void (*cb)(int reason, uint16_t pc)) { g_stopped_cb = cb; }
void dbg_set_line_lookup(bool (*cb)(uint16_t, const char **, int *)) { g_line_lookup = cb; }

static void enter_stop(int reason, uint16_t pc)
{
    dbg_note_stop(pc);
    g_stop_reason = reason;
    g_break_req = false;
    if (g_stopped_cb)
        g_stopped_cb(reason, pc);
}

void dbg_report_stop(void) { enter_stop(DBG_REASON_PAUSE, g_stop_pc); }

void dbg_before_going(void (*cb)(void)) { g_before_going = cb; }

static void go(void)
{
    void (*cb)(void) = g_before_going;
    g_before_going = NULL;
    if (cb)
        cb();
}

void dbg_continue(void)
{
    go();
    g_step = DBG_STEP_NONE;
    g_stopped = false;
}

/* The filter runs only after the bitmap has matched, so an address with no
 * breakpoint costs a single bit test. */
static bool bp_stops(uint16_t pc) { return bp_test(pc) && (!g_break_filter || g_break_filter(pc)); }

void dbg_go_on(bool here)
{
    const bool asked = here && g_when_stopped && g_when_runs;
    go();
    g_stopped = g_when_stopped = false;
    if (asked && bp_stops(g_stop_pc))
        enter_stop(DBG_REASON_BREAKPOINT, g_stop_pc);
}

void dbg_leave_entry(void)
{
    dbg_continue();
    if (bp_stops(g_stop_pc))
        enter_stop(DBG_REASON_BREAKPOINT, g_stop_pc);
}

void dbg_step(dbg_step_t kind)
{
    if (!g_stopped)
        return;
    go();
    g_step = kind;
    g_step_sp = g_stop_sp;
    g_step_line = 0;
    g_step_file = NULL;
    if (g_line_lookup)
        g_line_lookup(g_stop_pc, &g_step_file, &g_step_line);
    g_stopped = false;
}

void dbg_step_out(uint8_t sp)
{
    dbg_step(DBG_STEP_LINE_OUT);
    g_step_sp = (uint8_t)(sp - 1);
}

/* JSR pushes a return address, so a called subroutine runs with the 6502 SP
 * below the value it had at the step start, and RTS raises it back. Stepping
 * out and stepping over both read the call depth from that. */
static bool step_should_stop(uint16_t pc, uint8_t sp)
{
    if (g_step == DBG_STEP_INSTR)
        return true;
    if (g_step == DBG_STEP_LINE_OUT)
        return sp > g_step_sp;
    /* Without a line table, or without a start line because the program was
     * built without debug info, a line step has only call depth to go on: OVER
     * still runs callees to completion, while INTO becomes one instruction. */
    if (!g_line_lookup || g_step_line == 0)
    {
        if (g_step == DBG_STEP_LINE_OVER)
            return sp >= g_step_sp;
        return true;
    }
    if (g_step == DBG_STEP_LINE_OVER && sp < g_step_sp)
        return false;
    const char *f = NULL;
    int l = 0;
    if (g_line_lookup(pc, &f, &l) && l != 0 &&
        (l != g_step_line || f != g_step_file))
        return true;
    return false;
}

bool dbg_at_instruction(uint16_t pc, uint8_t sp, bool runs)
{
    g_cur_sp = sp;

    if (g_when && g_when(pc, runs))
    {
        g_stopped = g_when_stopped = true;
        g_when_runs = runs;
        g_stop_reason = DBG_REASON_PAUSE;
        g_stop_pc = pc;
        g_stop_sp = sp;
        g_when = NULL;
        return true;
    }
    if (g_pause_req)
    {
        enter_stop(DBG_REASON_PAUSE, pc);
        return true;
    }
    if (g_data_pending)
    {
        g_data_pending = false;
        if (!g_data_filter || g_data_filter(pc))
        {
            enter_stop(DBG_REASON_DATA, pc);
            return true;
        }
    }
    if (g_stop_at_entry)
    {
        g_stop_at_entry = false;
        enter_stop(DBG_REASON_ENTRY, pc);
        return true;
    }
    if (runs && g_step != DBG_STEP_NONE && step_should_stop(pc, sp))
    {
        enter_stop(DBG_REASON_STEP, pc);
        return true;
    }
    if (g_break_req)
    {
        enter_stop(DBG_REASON_BREAKPOINT, pc);
        return true;
    }
    /* Breakpoints are tested even in the middle of a step, so one inside a
     * stepped-over call still fires. */
    if (runs && bp_stops(pc))
    {
        enter_stop(DBG_REASON_BREAKPOINT, pc);
        return true;
    }
    return false;
}

void dbg_set_break_filter(bool (*cb)(uint16_t pc)) { g_break_filter = cb; }

void dbg_note_data_stop(uint16_t addr) { g_data_pending = true; g_data_addr = addr; }
void dbg_set_data_filter(bool (*cb)(uint16_t pc)) { g_data_filter = cb; }
uint16_t dbg_data_stop_addr(void) { return g_data_addr; }

void dbg_set_watch_cb(void (*cb)(uint16_t addr, uint8_t val, bool is_write)) { g_watch_cb = cb; }
void dbg_watch_access(uint16_t addr, uint8_t val, bool is_write)
{
    if (g_watch_cb)
        g_watch_cb(addr, val, is_write);
}
