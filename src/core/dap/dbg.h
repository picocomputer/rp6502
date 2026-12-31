/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The run/stop/step and breakpoint engine in dbg.c, shared by the DAP adapter
 * (dap.cpp) and the on-screen chips debugger (dbgui.cc). Entry points are called
 * with the machine held: on the thread that runs it, or by the window and the
 * DAP reader under the host's machine lock. The audio render reads none of it:
 * aud_step tells it whether the machine is held.
 */

#ifndef _CORE_DAP_DBG_H_
#define _CORE_DAP_DBG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum
{
    DBG_REASON_ENTRY,
    DBG_REASON_BREAKPOINT,
    DBG_REASON_STEP,
    DBG_REASON_PAUSE,
    DBG_REASON_DATA,
} dbg_reason_t;

typedef enum
{
    DBG_STEP_NONE,
    DBG_STEP_INSTR,
    DBG_STEP_LINE_OVER,
    DBG_STEP_LINE_INTO,
    DBG_STEP_LINE_OUT,
} dbg_step_t;

void dbg_set_active(bool on);
bool dbg_is_active(void);

void dbg_request_pause(void); /* does nothing while stopped */
void dbg_request_break(void); /* like a pause, but reported as a breakpoint hit */
void dbg_continue(void);
void dbg_step(dbg_step_t kind);
void dbg_step_out(uint8_t sp); /* runs until a return leaves the stack pointer so */
bool dbg_is_stopped(void);
int dbg_stop_reason(void); /* a dbg_reason_t */
uint16_t dbg_stop_pc(void);
void dbg_stop_at_entry(void); /* a one-shot stop at the first instruction */
/* Stop at pc without firing the stopped callback, so that a program exit can be
 * presented as a stop the client did not ask for. */
void dbg_note_stop(uint16_t pc);
/* The stopped 6502 was taken to pc. */
void dbg_note_pc(uint16_t pc);

void dbg_clear_breakpoints(void);
void dbg_add_breakpoint(uint16_t addr);
void dbg_remove_breakpoint(uint16_t addr);
bool dbg_has_breakpoint(uint16_t addr);
/* The addresses with a breakpoint, in rising order: how many were written. */
int dbg_breakpoints(uint16_t *out, int max);

/* Runs after a breakpoint address matches; returning false keeps the machine
 * running, which is how a condition, a hit count, or a logpoint is expressed.
 * NULL, the default, stops on every breakpoint. */
void dbg_set_break_filter(bool (*cb)(uint16_t pc));

/* A stop for a script, apart from the breakpoints and from what the user of the
 * debugger is told: cb is asked before each instruction, which runs unless an
 * interrupt drops it or a WAI or STP holds the 6502, and true stops there. That is
 * once; NULL takes it back. A step and a request to pause outlast such a stop.
 * dbg_report_stop makes it one of the user's after all, and tells the stopped
 * callback. */
void dbg_stop_when(bool (*cb)(uint16_t pc, bool runs));
bool dbg_stopped_when(void); /* it is stopped, by that */
void dbg_report_stop(void);

/* The machine goes on from any stop, and a step with it. With here, a breakpoint
 * where such a stop was, which has not been asked yet, can stop it. */
void dbg_go_on(bool here);

/* The machine goes on from the stop at its entry, where no breakpoint has been
 * asked yet: one on the first instruction stops it there. */
void dbg_leave_entry(void);

/* cb runs once, before the machine goes on from where it is stopped. */
void dbg_before_going(void (*cb)(void));

/* Watchpoints, which the Debug Adapter Protocol calls data breakpoints. The DAP
 * layer sets dbg_watch_armed to the number of watches, so the bus hook in
 * core/wdc/bus.c costs one branch per cycle when there are none. On a hit the
 * watch callback calls dbg_note_data_stop and the machine stops at the next
 * instruction boundary, by which time the access has completed. */
extern int dbg_watch_armed;
void dbg_note_data_stop(uint16_t data_addr);
uint16_t dbg_data_stop_addr(void);
/* Runs at that boundary; returning false keeps the machine running, as with
 * dbg_set_break_filter. */
void dbg_set_data_filter(bool (*cb)(uint16_t pc));
void dbg_set_watch_cb(void (*cb)(uint16_t addr, uint8_t val, bool is_write));
void dbg_watch_access(uint16_t addr, uint8_t val, bool is_write);

/* One observer only. The on-screen debugger polls dbg_is_stopped instead, which
 * leaves this callback to the DAP adapter. */
void dbg_set_stopped_cb(void (*cb)(int reason, uint16_t pc));

/* Source-level stepping needs this map from address to file and line. Without
 * it, the default, a step into runs as an instruction step, while step over and
 * step out still work from call depth alone. */
void dbg_set_line_lookup(bool (*cb)(uint16_t addr, const char **file, int *line));

/* Called by bus.c on each opcode fetch while the debugger is active. Where the
 * instruction does not run (cpu_fetch), no breakpoint and no step stops, but a
 * request to pause does. */
bool dbg_at_instruction(uint16_t pc, uint8_t sp, bool runs);

#endif /* _CORE_DAP_DBG_H_ */
