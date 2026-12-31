/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The run/stop/step and breakpoint engine in dbg.c, shared by the DAP adapter
 * (dap.cpp) and the windows of the debug overlay (host/sokol/dbg). Entry points are called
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

/* The breakpoints, all in one table: those of the editor, which dap.cpp puts
 * here, and those of the debug overlay's windows. Each has one owner, and only
 * its owner changes or removes it. The table is in the order of the addresses. */
typedef enum
{
    DBG_BP_RUN,    /* the instruction at addr runs */
    DBG_BP_ACCESS, /* one of width bytes from addr is read or written */
    DBG_BP_BYTE,   /* the byte at addr comes to compare so with val */
    DBG_BP_WORD,   /* the same for the word there */
    DBG_BP_IRQ,    /* an interrupt is asked for */
    DBG_BP_NMI,
} dbg_bp_kind_t;

typedef enum
{
    DBG_BP_WINDOW, /* made in the overlay */
    DBG_BP_SOURCE, /* the editor's: on a line of a file, */
    DBG_BP_FUNCTION, /* a function, */
    DBG_BP_INSTRUCTION, /* an address, */
    DBG_BP_DATA,   /* and what it watches */
} dbg_bp_origin_t;

typedef enum
{
    DBG_BP_EQ,
    DBG_BP_NE,
    DBG_BP_GT,
    DBG_BP_LT,
    DBG_BP_GE,
    DBG_BP_LE,
} dbg_bp_compare_t;

typedef struct
{
    int id; /* its own for as long as the emulator runs, from 1 */
    uint8_t kind, origin;
    uint8_t compare;   /* of DBG_BP_BYTE and DBG_BP_WORD */
    bool read, write;  /* of DBG_BP_ACCESS */
    bool enabled;
    bool placed;       /* false: the program has no such place, and it stops nowhere */
    uint16_t addr;
    uint16_t width;    /* how many bytes from addr it watches */
    int overlay;       /* it is for the code of this overlay, or OVERLAY_NONE */
    int of;            /* the id of the breakpoint that it is another place of, or 0 */
    int val;
    unsigned long hits; /* the times it was reached, or that its condition held */
    bool stopped;      /* it stopped the program, which has not gone on since */
    /* What the editor asked for, as it was typed there; NULL for none. */
    char *name;        /* "main.c:27", a function, a variable */
    char *condition;
    char *hit_rule;    /* ">= 3" */
    char *log;         /* it does not stop, and writes this */
    bool was, due;     /* dbg.c's */
} dbg_bp_t;

/* A copy of it joins the table, texts and all; id is ignored. Its id. */
int dbg_bp_add(const dbg_bp_t *bp);
/* Another place of a breakpoint on a line that is in several overlays: where
 * that line runs in another one. It is in the table as a breakpoint with an
 * id of its own, and stops as the first does. Its id. */
int dbg_bp_also(int id, uint16_t addr, int overlay);
/* With its other places, and from another place all of them. */
void dbg_bp_remove(int id);
/* Another program is there: where it is in that, or that it has no place. Its
 * other places go. */
void dbg_bp_place(int id, bool placed, uint16_t addr, int overlay);
int dbg_bp_count(void);
dbg_bp_t *dbg_bp_at(int i);
dbg_bp_t *dbg_bp_find(int id); /* NULL when there is none */
/* Whether the code it is for is in memory, as of the last look. */
bool dbg_bp_loaded(const dbg_bp_t *bp);
/* What it stops on, in words: "it runs and i == 2", "byte == $05". */
void dbg_bp_what(const dbg_bp_t *bp, char *out, size_t size);

/* What the overlay does. None of it changes a breakpoint of the editor, which
 * shows its own and cannot be told of all that could be done to one here. */
typedef enum
{
    DBG_MARK_NONE,
    DBG_MARK_OFF,    /* the overlay's, switched off */
    DBG_MARK_EDITOR, /* the editor's */
    DBG_MARK_ON,     /* the overlay's */
} dbg_mark_t;
/* The mark of the instruction at addr, for the code that is in memory. */
int dbg_bp_mark(uint16_t addr);
/* A click on that mark: the overlay's breakpoint there goes, and where there is
 * none, one comes. False where the editor has one, and nothing changes. */
bool dbg_bp_click(uint16_t addr);
/* A breakpoint of the overlay. A second one where it runs is the first. Its id. */
int dbg_bp_window_add(int kind, uint16_t addr, int compare, int val);
/* The same where the code of one overlay of the program runs, loaded or not. */
int dbg_bp_window_run(uint16_t addr, int overlay);
/* False for a breakpoint of the editor, which stays as it is. */
bool dbg_bp_window_switch(int id, bool on);
bool dbg_bp_window_remove(int id);
/* An interrupt was asked for: the breakpoints on it stop the next instruction. */
void dbg_interrupt(bool nmi);

/* By address, the overlay's that stop where an instruction runs. */
void dbg_clear_breakpoints(void); /* every one, the editor's too */
void dbg_add_breakpoint(uint16_t addr);
void dbg_remove_breakpoint(uint16_t addr);

/* Runs for each breakpoint that is reached; returning false keeps the machine
 * running, which is how a condition, a hit count, or a logpoint is expressed.
 * dbg_bp_asked is the breakpoint in question. NULL, the default, stops on
 * every breakpoint. */
void dbg_set_break_filter(bool (*cb)(uint16_t pc));
dbg_bp_t *dbg_bp_asked(void);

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

/* Watchpoints, which the Debug Adapter Protocol calls data breakpoints, are the
 * DBG_BP_ACCESS of the table. dbg_watch_armed is how many there are, so the
 * bus hook in core/wdc/bus.c costs one branch per cycle when there are none.
 * On a hit the machine stops at the next instruction boundary, by which time
 * the access has completed. cb sees every access while any is armed. */
extern int dbg_watch_armed;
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
