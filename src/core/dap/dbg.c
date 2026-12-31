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
#include "core/dap/program.h"
#include "core/ria/regs.h"
#include "core/sys/sst.h"
#include "core/wdc/sram.h"
#include <stdio.h>
#include <stdlib.h>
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
static bool g_data_pending; /* an access that a breakpoint watches was made */

/* The table, by address and then by id, and what is quick to ask of it. */
static dbg_bp_t **g_list;
static int g_count, g_room;
static int g_last_id;
static dbg_bp_t *g_asked;
static uint8_t g_bp[0x10000 / 8]; /* by address, whether one stops where that runs */
static int g_compares;            /* how many look at a value */
static dbg_bp_t **g_on_memory;    /* those on memory and not on an instruction, in no order, */
static int g_on_memory_count;     /* so that a bus cycle looks at no other */
static bool g_due;                /* one of them, or one on an interrupt, is to stop */
static bool g_marked;             /* some have stopped set */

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
    X(SKIP, g_data_pending)                                 \
    X(SKIP, g_list)                                         \
    X(SKIP, g_count)                                        \
    X(SKIP, g_room)                                         \
    X(SKIP, g_last_id)                                      \
    X(SKIP, g_asked)                                        \
    X(SKIP, g_bp)                                           \
    X(SKIP, g_compares)                                     \
    X(SKIP, g_on_memory)                                    \
    X(SKIP, g_on_memory_count)                              \
    X(SKIP, g_due)                                          \
    X(SKIP, g_marked)                                       \
    X(SKIP, g_stopped_cb)                                   \
    X(SKIP, g_line_lookup)                                  \
    X(SKIP, g_watch_cb)
SST_TABLE(dbg, DBG_SST)

void dbg_set_active(bool on) { g_active = on; }
bool dbg_is_active(void) { return g_active; }

void dbg_request_pause(void) { g_pause_req = !g_stopped || g_when_stopped; }
void dbg_request_break(void) { g_break_req = true; }

static inline bool bp_test(uint16_t a) { return (g_bp[a >> 3] >> (a & 7)) & 1u; }

/* ---- the table ---- */

/* The first at an address or after it. */
static int first_at(uint16_t addr)
{
    int lo = 0, hi = g_count;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (g_list[mid]->addr < addr)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static bool armed(const dbg_bp_t *bp) { return bp->enabled && bp->placed; }

/* Whether any stops where the instruction at an address runs. */
static void index_address(uint16_t a)
{
    g_bp[a >> 3] &= (uint8_t)~(1u << (a & 7));
    for (int i = first_at(a); i < g_count && g_list[i]->addr == a; i++)
        if (g_list[i]->kind == DBG_BP_RUN && armed(g_list[i]))
            g_bp[a >> 3] |= (uint8_t)(1u << (a & 7));
}

/* It joins what is counted, or with -1 leaves it. */
static void count(const dbg_bp_t *bp, int by)
{
    if (bp->kind == DBG_BP_ACCESS && armed(bp))
        dbg_watch_armed += by;
    if (bp->kind == DBG_BP_BYTE || bp->kind == DBG_BP_WORD)
        g_compares += by;
}

static bool on_memory(const dbg_bp_t *bp)
{
    return bp->kind == DBG_BP_ACCESS || bp->kind == DBG_BP_BYTE || bp->kind == DBG_BP_WORD;
}

static int place_of(const dbg_bp_t *bp)
{
    int i = first_at(bp->addr);
    while (i < g_count && g_list[i] != bp)
        i++;
    return i;
}

static void take_out(dbg_bp_t *bp)
{
    const int i = place_of(bp);
    count(bp, -1);
    memmove(g_list + i, g_list + i + 1, (size_t)(g_count - i - 1) * sizeof *g_list);
    g_count--;
    for (int k = 0; k < g_on_memory_count; k++)
        if (g_on_memory[k] == bp)
            g_on_memory[k--] = g_on_memory[--g_on_memory_count];
    index_address(bp->addr);
}

static void put_in(dbg_bp_t *bp)
{
    if (g_count == g_room)
    {
        g_room = g_room ? g_room * 2 : 16;
        g_list = realloc(g_list, (size_t)g_room * sizeof *g_list);
        g_on_memory = realloc(g_on_memory, (size_t)g_room * sizeof *g_on_memory);
    }
    if (on_memory(bp))
        g_on_memory[g_on_memory_count++] = bp;
    int i = first_at(bp->addr);
    while (i < g_count && g_list[i]->addr == bp->addr && g_list[i]->id < bp->id)
        i++;
    memmove(g_list + i + 1, g_list + i, (size_t)(g_count - i) * sizeof *g_list);
    g_list[i] = bp;
    g_count++;
    count(bp, 1);
    index_address(bp->addr);
}

static char *copy_of(const char *text)
{
    if (!text || !text[0])
        return NULL;
    char *copy = malloc(strlen(text) + 1);
    strcpy(copy, text);
    return copy;
}

static void discard(dbg_bp_t *bp)
{
    free(bp->name);
    free(bp->condition);
    free(bp->hit_rule);
    free(bp->log);
    free(bp);
}

/* A byte as the 6502 reads it, without what a read of a register of the RIA does. */
static uint8_t peek(uint16_t a) { return a >= 0xFFE0 ? regs[a & 0x1F] : sram[a]; }

static bool value_is(const dbg_bp_t *bp)
{
    const int v = bp->kind == DBG_BP_BYTE ? peek(bp->addr) : peek(bp->addr) | peek((uint16_t)(bp->addr + 1)) << 8;
    switch (bp->compare)
    {
    case DBG_BP_EQ: return v == bp->val;
    case DBG_BP_NE: return v != bp->val;
    case DBG_BP_GT: return v > bp->val;
    case DBG_BP_LT: return v < bp->val;
    case DBG_BP_GE: return v >= bp->val;
    default: return v <= bp->val;
    }
}

int dbg_bp_add(const dbg_bp_t *from)
{
    dbg_bp_t *bp = malloc(sizeof *bp);
    *bp = *from;
    bp->id = ++g_last_id;
    bp->name = copy_of(from->name);
    bp->condition = copy_of(from->condition);
    bp->hit_rule = copy_of(from->hit_rule);
    bp->log = copy_of(from->log);
    bp->hits = 0;
    bp->stopped = bp->due = false;
    /* What is so already does not stop it. */
    bp->was = (bp->kind == DBG_BP_BYTE || bp->kind == DBG_BP_WORD) && value_is(bp);
    put_in(bp);
    return bp->id;
}

dbg_bp_t *dbg_bp_find(int id)
{
    for (int i = 0; i < g_count; i++)
        if (g_list[i]->id == id)
            return g_list[i];
    return NULL;
}

int dbg_bp_also(int id, uint16_t addr, int overlay)
{
    const dbg_bp_t *first = dbg_bp_find(id);
    if (!first)
        return 0;
    dbg_bp_t bp = *first;
    bp.addr = addr;
    bp.overlay = overlay;
    bp.of = id;
    return dbg_bp_add(&bp);
}

/* Takes the other places of a breakpoint out of the table. */
static void remove_also(int id)
{
    for (int i = g_count; i--;)
        if (g_list[i]->of == id)
        {
            dbg_bp_t *bp = g_list[i];
            take_out(bp);
            discard(bp);
        }
}

void dbg_bp_remove(int id)
{
    dbg_bp_t *bp = dbg_bp_find(id);
    if (!bp)
        return;
    if (bp->of && dbg_bp_find(bp->of))
        bp = dbg_bp_find(bp->of);
    remove_also(bp->id);
    take_out(bp);
    discard(bp);
}

void dbg_bp_place(int id, bool placed, uint16_t addr, int overlay)
{
    dbg_bp_t *bp = dbg_bp_find(id);
    if (!bp)
        return;
    remove_also(id);
    take_out(bp);
    bp->placed = placed;
    bp->addr = addr;
    bp->overlay = overlay;
    put_in(bp);
}

int dbg_bp_count(void) { return g_count; }
dbg_bp_t *dbg_bp_at(int i) { return g_list[i]; }
dbg_bp_t *dbg_bp_asked(void) { return g_asked; }

bool dbg_bp_loaded(const dbg_bp_t *bp)
{
    const overlays_t *ov = program_overlays();
    return bp->overlay < 0 || (ov && bp->overlay < ov->count && ov->at[bp->overlay].loaded);
}

void dbg_bp_what(const dbg_bp_t *bp, char *out, size_t size)
{
    const char *const compares[] = {"==", "!=", ">", "<", ">=", "<="};
    int n;
    switch (bp->kind)
    {
    case DBG_BP_RUN:
        n = snprintf(out, size, "it runs");
        break;
    case DBG_BP_ACCESS:
        n = snprintf(out, size, "it is %s", bp->read && bp->write ? "read or written" : bp->read ? "read" : "written");
        break;
    case DBG_BP_BYTE:
        n = snprintf(out, size, "byte %s $%02X", compares[bp->compare], (unsigned)bp->val);
        break;
    case DBG_BP_WORD:
        n = snprintf(out, size, "word %s $%04X", compares[bp->compare], (unsigned)bp->val);
        break;
    default:
        n = snprintf(out, size, "%s comes", bp->kind == DBG_BP_IRQ ? "IRQ" : "NMI");
        break;
    }
    if (bp->condition && (size_t)n < size)
        n += snprintf(out + n, size - (size_t)n, " and %s", bp->condition);
    if (bp->hit_rule && (size_t)n < size)
        n += snprintf(out + n, size - (size_t)n, ", hit count %s", bp->hit_rule);
    if (bp->log && (size_t)n < size)
        snprintf(out + n, size - (size_t)n, ", only writes \"%s\"", bp->log);
}

/* ---- what the overlay does ---- */

/* Whether it is one that stops where the code in memory at addr runs. */
static bool runs_here(const dbg_bp_t *bp) { return bp->kind == DBG_BP_RUN && bp->placed && dbg_bp_loaded(bp); }

int dbg_bp_mark(uint16_t addr)
{
    int mark = DBG_MARK_NONE;
    for (int i = first_at(addr); i < g_count && g_list[i]->addr == addr; i++)
    {
        const dbg_bp_t *bp = g_list[i];
        if (!runs_here(bp))
            continue;
        const int is = bp->origin != DBG_BP_WINDOW ? DBG_MARK_EDITOR : bp->enabled ? DBG_MARK_ON : DBG_MARK_OFF;
        if (is > mark)
            mark = is;
    }
    return mark;
}

static int window_run_add(uint16_t addr, int overlay)
{
    for (int i = first_at(addr); i < g_count && g_list[i]->addr == addr; i++)
        if (g_list[i]->kind == DBG_BP_RUN && g_list[i]->origin == DBG_BP_WINDOW && g_list[i]->overlay == overlay)
        {
            dbg_bp_window_switch(g_list[i]->id, true);
            return g_list[i]->id;
        }
    dbg_bp_t bp = {0};
    bp.kind = DBG_BP_RUN;
    bp.origin = DBG_BP_WINDOW;
    bp.enabled = bp.placed = true;
    bp.addr = addr;
    bp.overlay = overlay;
    return dbg_bp_add(&bp);
}

/* The overlay whose code is at an address now. */
static int overlay_at(uint16_t addr)
{
    program_where_t w;
    program_where(addr, &w);
    return w.overlay;
}

bool dbg_bp_click(uint16_t addr)
{
    bool editors = false, removed = false;
    for (int i = first_at(addr); i < g_count && g_list[i]->addr == addr; i++)
    {
        dbg_bp_t *bp = g_list[i];
        if (!runs_here(bp))
            continue;
        if (bp->origin != DBG_BP_WINDOW)
            editors = true;
        else
        {
            /* Its other places go with it, so the table is read again. */
            dbg_bp_remove(bp->id);
            removed = true;
            i = first_at(addr) - 1;
        }
    }
    if (removed)
        return true;
    if (editors)
        return false;
    window_run_add(addr, overlay_at(addr));
    return true;
}

int dbg_bp_window_add(int kind, uint16_t addr, int compare, int val)
{
    if (kind == DBG_BP_RUN)
        return window_run_add(addr, overlay_at(addr));
    dbg_bp_t bp = {0};
    bp.kind = (uint8_t)kind;
    bp.origin = DBG_BP_WINDOW;
    bp.enabled = bp.placed = true;
    bp.addr = addr;
    bp.overlay = OVERLAY_NONE;
    bp.compare = (uint8_t)compare;
    bp.val = val;
    bp.width = kind == DBG_BP_WORD ? 2 : 1;
    return dbg_bp_add(&bp);
}

int dbg_bp_window_run(uint16_t addr, int overlay) { return window_run_add(addr, overlay); }

bool dbg_bp_window_switch(int id, bool on)
{
    dbg_bp_t *bp = dbg_bp_find(id);
    if (!bp || bp->origin != DBG_BP_WINDOW)
        return false;
    count(bp, -1);
    bp->enabled = on;
    count(bp, 1);
    index_address(bp->addr);
    return true;
}

bool dbg_bp_window_remove(int id)
{
    const dbg_bp_t *bp = dbg_bp_find(id);
    if (!bp || bp->origin != DBG_BP_WINDOW)
        return false;
    dbg_bp_remove(id);
    return true;
}

void dbg_interrupt(bool nmi)
{
    for (int i = 0; i < g_count; i++)
        if (g_list[i]->kind == (nmi ? DBG_BP_NMI : DBG_BP_IRQ) && g_list[i]->enabled)
            g_list[i]->due = g_due = true;
}

void dbg_add_breakpoint(uint16_t a) { window_run_add(a, OVERLAY_NONE); }

void dbg_remove_breakpoint(uint16_t a)
{
    for (int i = first_at(a); i < g_count && g_list[i]->addr == a; i++)
        if (g_list[i]->kind == DBG_BP_RUN && g_list[i]->origin == DBG_BP_WINDOW)
        {
            dbg_bp_remove(g_list[i]->id);
            i = first_at(a) - 1;
        }
}

void dbg_clear_breakpoints(void)
{
    for (int i = 0; i < g_count; i++)
        discard(g_list[i]);
    g_count = g_on_memory_count = g_compares = dbg_watch_armed = 0;
    g_due = g_data_pending = g_marked = false;
    memset(g_bp, 0, sizeof g_bp);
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
    /* Those on a value or an interrupt that came due are part of this stop,
     * whatever else it is for. */
    for (int i = 0; g_due && i < g_count; i++)
        if (g_list[i]->due && g_list[i]->kind != DBG_BP_ACCESS)
        {
            g_list[i]->due = false;
            g_list[i]->stopped = g_marked = true;
            g_list[i]->hits++;
        }
    g_due = false;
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
    for (int i = 0; g_marked && i < g_count; i++)
        g_list[i]->stopped = false;
    g_marked = false;
}

void dbg_continue(void)
{
    go();
    g_step = DBG_STEP_NONE;
    g_stopped = false;
}

/* Whether one that was reached stops: the filter has its say. */
static bool asked_stops(dbg_bp_t *bp, uint16_t pc)
{
    bp->hits++;
    g_asked = bp;
    const bool stops = !g_break_filter || g_break_filter(pc);
    g_asked = NULL;
    if (stops)
        bp->stopped = g_marked = true;
    return stops;
}

/* The table is looked at only after the bitmap has matched, so an address with
 * no breakpoint costs a single bit test. Each one there is asked, and one in
 * an overlay only while that is loaded. */
static bool bp_stops(uint16_t pc)
{
    if (!bp_test(pc))
        return false;
    bool stops = false, looked = false;
    for (int i = first_at(pc); i < g_count && g_list[i]->addr == pc; i++)
    {
        dbg_bp_t *bp = g_list[i];
        if (bp->kind != DBG_BP_RUN || !armed(bp))
            continue;
        if (bp->overlay != OVERLAY_NONE && !looked)
        {
            program_look();
            looked = true;
        }
        if (dbg_bp_loaded(bp))
            stops = asked_stops(bp, pc) || stops;
    }
    return stops;
}

/* The breakpoints on a value, before each instruction: one stops when its
 * value comes to be so, and not for as long as it stays so. */
static void look_at_values(void)
{
    for (int i = 0; i < g_on_memory_count; i++)
        if (g_on_memory[i]->kind != DBG_BP_ACCESS)
        {
            dbg_bp_t *bp = g_on_memory[i];
            const bool is = value_is(bp);
            if (is && !bp->was && bp->enabled)
                bp->due = g_due = true;
            bp->was = is;
        }
}

/* Whether one of the breakpoints whose memory was read or written stops. */
static bool access_stops(uint16_t pc)
{
    bool stops = false;
    for (int i = 0; i < g_count; i++)
        if (g_list[i]->due && g_list[i]->kind == DBG_BP_ACCESS)
        {
            g_list[i]->due = false;
            stops = asked_stops(g_list[i], pc) || stops;
        }
    return stops;
}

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

    if (g_compares)
        look_at_values();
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
        if (access_stops(pc))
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
    if (g_break_req || g_due)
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

void dbg_set_watch_cb(void (*cb)(uint16_t addr, uint8_t val, bool is_write)) { g_watch_cb = cb; }
void dbg_watch_access(uint16_t addr, uint8_t val, bool is_write)
{
    if (g_watch_cb)
        g_watch_cb(addr, val, is_write);
    for (int i = 0; i < g_on_memory_count; i++)
    {
        dbg_bp_t *bp = g_on_memory[i];
        if (bp->kind == DBG_BP_ACCESS && armed(bp) && (is_write ? bp->write : bp->read) &&
            addr >= bp->addr && addr < (uint32_t)bp->addr + bp->width)
            bp->due = g_data_pending = true;
    }
}
