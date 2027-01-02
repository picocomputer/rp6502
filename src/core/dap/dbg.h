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
 * here, and those of the debug overlay's windows. Where the Debug Adapter
 * Protocol can tell the editor, the two are one set: a breakpoint that the
 * overlay makes on a line of the source becomes the editor's, and the overlay
 * removes the editor's on a line, a function or data. The rest is the
 * emulator's alone, and an instruction breakpoint the editor's alone. The table
 * is in the order of the addresses. */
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
    bool xram;         /* addr is in XRAM, where no instruction runs */
    uint16_t addr;
    uint16_t width;    /* how many bytes from addr it watches */
    int overlay;       /* it is for the code or the bytes of this overlay, or OVERLAY_NONE */
    int of;            /* the id of the breakpoint that it is another place of, or 0 */
    int val;
    unsigned long hits; /* the times it was reached, or that its condition held */
    bool stopped;      /* it stopped the program, which has not gone on since */
    /* What it was made from; NULL for none. The editor's: "main.c:27", a
     * function, a variable. The overlay's: the symbol that its address was
     * typed as, or the line of the source, which is also in file and line. */
    char *name;
    char *file;        /* as the program has it */
    int line;
    /* What the editor asked for, as it was typed there; NULL for none. */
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
/* Of a breakpoint and its other places, the one that counts now: the first
 * that has a place in what is loaded, or the breakpoint itself when none has. */
const dbg_bp_t *dbg_bp_now(const dbg_bp_t *bp);
/* It is the editor's from now on, with its other places. */
void dbg_bp_give(int id, int origin, const char *name);
/* What the editor asks of it now. */
void dbg_bp_texts(int id, const char *condition, const char *hit_rule, const char *log);

/* The editor, while one is connected. Both are asked with the machine held. */
typedef struct
{
    /* The overlay made a breakpoint where an instruction runs. True: the
     * instruction has a line of the source, the editor was told of a new
     * breakpoint there, and it is the editor's (dbg_bp_give). */
    bool (*made)(int id);
    /* The overlay takes one of the editor's away. True: the editor was told
     * that it is gone. False for one that it cannot be told of. */
    bool (*removed)(int id);
} dbg_editor_t;
void dbg_set_editor(const dbg_editor_t *editor);
bool dbg_has_editor(void); /* whether one was set */
/* Whether the overlay can take it away: its own, and one of the editor's on a
 * line, a function or data while the editor can be told. */
bool dbg_bp_removable(const dbg_bp_t *bp);

/* A place as it is typed in a box of the overlay: an expression of the script
 * language, which the host works out once. A symbol says which memory it is
 * in, a number alone is an address of the 6502, and XRAM is the symbol at the
 * start of extended RAM: mote, sprites + 6 * 4, $0200, XRAM+$C400. */
typedef struct
{
    uint16_t addr;
    bool xram;
    int overlay;   /* that a symbol is in, or OVERLAY_NONE */
    uint32_t size; /* of a symbol alone, 1 with more around it; 0 without one that is an address */
    bool named;    /* it has a name of the program, which another build can move */
} dbg_place_t;
/* The places that a text means: one, or for a symbol that overlays which take
 * turns have, one in each of them (program_places). Returns how many of out[]
 * it set, up to max; 0 for none, and why says why. The host sets it. */
extern int (*dbg_places)(const char *text, dbg_place_t *out, int max, char *why, size_t why_size);

/* Another program was opened, or none: a breakpoint of the overlay that was
 * made from a symbol or a line of the source goes where that is now, in each
 * overlay that has it, or has no place: its expression is worked out again. One
 * made from an address stays there. */
void dbg_program_opened(void);
/* What it stops on, its kind first: "Execute and i == 2", "Byte == $05",
 * "Written". */
void dbg_bp_what(const dbg_bp_t *bp, char *out, size_t size);

/* What the overlay does. */
typedef enum
{
    DBG_MARK_NONE,
    DBG_MARK_OFF,    /* the emulator's, switched off */
    DBG_MARK_EDITOR, /* the editor's, which the overlay cannot take away */
    DBG_MARK_ON,     /* one that a click takes away */
} dbg_mark_t;
/* The mark of the instruction at addr, for the code that is in memory. */
int dbg_bp_mark(uint16_t addr);
/* A click on that mark: the breakpoints there that the overlay can take away
 * go, and where there is none at all, one comes. False where nothing changes:
 * the editor has an instruction breakpoint there. */
bool dbg_bp_click(uint16_t addr);
/* A breakpoint that the overlay makes, and its id. from is the expression
 * with a symbol that addr was typed as, with the overlay of the program that
 * the symbol is in or OVERLAY_NONE, or NULL for an address. One on a symbol of an overlay counts
 * while that overlay is loaded, and one on a symbol that overlays which take
 * turns have is in each of them (program_places). One where an instruction
 * runs is the one that the overlay has there already, and the editor is asked
 * to take it. */
int dbg_bp_window_add(int kind, uint16_t addr, int overlay, int compare, int val, const char *from);
/* One on a read or a write of width bytes from addr, which are those of one
 * overlay of the program, or of none with OVERLAY_NONE: from and overlay as
 * above. */
int dbg_bp_window_access(uint16_t addr, int overlay, uint16_t width, bool read, bool write, const char *from);
/* The same two for a place in XRAM: one on a value there, and one on a read
 * or a write that the program makes through RW0 or RW1 of the RIA. */
int dbg_bp_window_add_xram(int kind, uint16_t addr, int overlay, int compare, int val, const char *from);
int dbg_bp_window_access_xram(uint16_t addr, int overlay, uint16_t width, bool read, bool write, const char *from);
/* One on the first instruction of a line of the source, in each overlay that
 * has the line. 0 for a line without code. */
int dbg_bp_window_line(const char *file, int line);
/* With its other places. False for a breakpoint of the editor, which has no
 * switch. */
bool dbg_bp_window_switch(int id, bool on);
/* With its other places. False for one that stays: dbg_bp_removable. */
bool dbg_bp_window_remove(int id);
/* An interrupt was asked for: the breakpoints on it stop the next instruction. */
void dbg_interrupt(bool nmi);

/* By address, the emulator's that stop where an instruction runs. The editor
 * is not asked to take them. */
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
/* The same for a byte of XRAM that the 6502 read or wrote through RW0 or RW1
 * of the RIA. What the video and the sound read there is not told. */
void dbg_xram_access(uint16_t addr, bool is_write);
/* And for the n bytes of XRAM from addr that an OS call wrote for the program,
 * as a read of a file into XRAM does. The 6502 is then waiting for the call, so
 * the machine stops there, before the call returns. What an input device keeps
 * up to date in XRAM is not told. */
void dbg_xram_written(uint16_t addr, uint32_t n);
/* Who else is told of it, with or without a breakpoint: the Memory Heatmap. */
extern void (*dbg_xram_written_told)(uint16_t addr, uint32_t n);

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
