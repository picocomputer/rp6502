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
#include "core/sys/xram.h"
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
static dbg_editor_t g_editor;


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
    X(SKIP, dbg_xram_written_told)                          \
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
    X(SKIP, g_watch_cb)                                     \
    X(SKIP, g_editor)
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
    free(bp->file);
    free(bp->condition);
    free(bp->hit_rule);
    free(bp->log);
    free(bp);
}

/* A byte as the 6502 reads it, without what a read of a register of the RIA
 * does, or a byte of XRAM. */
static uint8_t peek(bool in_xram, uint16_t a) { return in_xram ? xram[a] : a >= 0xFFE0 ? regs[a & 0x1F] : sram[a]; }

static bool value_is(const dbg_bp_t *bp)
{
    const int v = bp->kind == DBG_BP_BYTE ? peek(bp->xram, bp->addr)
                                          : peek(bp->xram, bp->addr) | peek(bp->xram, (uint16_t)(bp->addr + 1)) << 8;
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

/* The same of one on a symbol of an overlay, which is its byte only while
 * that overlay is loaded. */
static bool holds(const dbg_bp_t *bp) { return dbg_bp_loaded(bp) && value_is(bp); }

int dbg_bp_add(const dbg_bp_t *from)
{
    dbg_bp_t *bp = malloc(sizeof *bp);
    *bp = *from;
    bp->id = ++g_last_id;
    bp->name = copy_of(from->name);
    bp->file = copy_of(from->file);
    bp->condition = copy_of(from->condition);
    bp->hit_rule = copy_of(from->hit_rule);
    bp->log = copy_of(from->log);
    bp->hits = 0;
    bp->stopped = bp->due = false;
    /* What is so already does not stop it. */
    bp->was = (bp->kind == DBG_BP_BYTE || bp->kind == DBG_BP_WORD) && holds(bp);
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

void dbg_bp_give(int id, int origin, const char *name)
{
    for (int i = 0; i < g_count; i++)
        if (g_list[i]->id == id || g_list[i]->of == id)
        {
            dbg_bp_t *bp = g_list[i];
            bp->origin = (uint8_t)origin;
            free(bp->name);
            bp->name = copy_of(name);
        }
}

void dbg_bp_texts(int id, const char *condition, const char *hit_rule, const char *log)
{
    for (int i = 0; i < g_count; i++)
        if (g_list[i]->id == id || g_list[i]->of == id)
        {
            dbg_bp_t *bp = g_list[i];
            free(bp->condition);
            free(bp->hit_rule);
            free(bp->log);
            bp->condition = copy_of(condition);
            bp->hit_rule = copy_of(hit_rule);
            bp->log = copy_of(log);
        }
}

void dbg_set_editor(const dbg_editor_t *editor) { g_editor = editor ? *editor : (dbg_editor_t){0}; }

bool dbg_bp_removable(const dbg_bp_t *bp)
{
    return bp->origin == DBG_BP_WINDOW || (bp->origin != DBG_BP_INSTRUCTION && g_editor.removed);
}

int dbg_bp_count(void) { return g_count; }
dbg_bp_t *dbg_bp_at(int i) { return g_list[i]; }
dbg_bp_t *dbg_bp_asked(void) { return g_asked; }

bool dbg_bp_loaded(const dbg_bp_t *bp)
{
    const overlays_t *ov = program_overlays();
    return bp->overlay < 0 || (ov && bp->overlay < ov->count && ov->at[bp->overlay].loaded);
}

const dbg_bp_t *dbg_bp_now(const dbg_bp_t *bp)
{
    for (int i = 0; i < g_count; i++)
        if ((g_list[i] == bp || g_list[i]->of == bp->id) && g_list[i]->placed && dbg_bp_loaded(g_list[i]))
            return g_list[i];
    return bp;
}

bool dbg_has_editor(void) { return g_editor.made != NULL; }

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
        const int is = !dbg_bp_removable(bp) ? DBG_MARK_EDITOR : bp->enabled ? DBG_MARK_ON : DBG_MARK_OFF;
        if (is > mark)
            mark = is;
    }
    return mark;
}

/* The editor takes a new one where an instruction runs, if one is connected
 * and the instruction has a line. */
static int offered(int id)
{
    if (g_editor.made)
        g_editor.made(id);
    return id;
}

/* The emulator's where the code of an overlay runs at an address, with its id
 * negative, or a new one. */
static int window_run_add(uint16_t addr, int overlay, const char *from)
{
    for (int i = first_at(addr); i < g_count && g_list[i]->addr == addr; i++)
        if (g_list[i]->kind == DBG_BP_RUN && g_list[i]->origin == DBG_BP_WINDOW && g_list[i]->overlay == overlay)
        {
            dbg_bp_window_switch(g_list[i]->id, true);
            return -g_list[i]->id;
        }
    dbg_bp_t bp = {0};
    bp.kind = DBG_BP_RUN;
    bp.origin = DBG_BP_WINDOW;
    bp.enabled = bp.placed = true;
    bp.addr = addr;
    bp.overlay = overlay;
    bp.name = (char *)from;
    return dbg_bp_add(&bp);
}

/* ---- a place as it is typed ---- */

enum { PLACES = 64 }; /* the most that are asked for */

static const char *trimmed(const char *text, size_t *len)
{
    while (*len && text[0] == ' ')
        text++, --*len;
    while (*len && text[*len - 1] == ' ')
        --*len;
    return text;
}

/* A number of up to $FFFF: in hex after a $, and else in the base given. */
static bool typed_number(const char *text, size_t len, int base, uint16_t *out)
{
    char digits[8], *end;
    text = trimmed(text, &len);
    if (len && text[0] == '$')
        text++, len--, base = 16;
    if (!len || len >= sizeof digits)
        return false;
    memcpy(digits, text, len);
    digits[len] = 0;
    const unsigned long value = strtoul(digits, &end, base);
    *out = (uint16_t)value;
    return !*end && digits[0] != '-' && digits[0] != '+' && value <= 0xFFFF;
}

/* The places of a symbol, in RAM or in XRAM. */
static int symbol_places(const char *text, size_t len, dbg_place_t *out, int max, char *why, size_t why_size)
{
    program_place_t places[PLACES];
    const int count = program_places(text, len, places, max, why, why_size);
    for (int i = 0; i < count; i++)
        out[i] = (dbg_place_t){places[i].addr, places[i].xram, places[i].overlay, places[i].size};
    return count;
}

/* The places of a symbol, or of xram( ) around a number or a symbol of XRAM.
 * A symbol of RAM there is refused, and why says so. */
static int named_places(const char *at, size_t len, dbg_place_t *out, int max, bool *refused, char *why, size_t why_size)
{
    uint16_t number;
    if (len <= 6 || memcmp(at, "xram(", 5) || at[len - 1] != ')')
        return symbol_places(at, len, out, max, why, why_size);
    if (typed_number(at + 5, len - 6, 16, &number))
    {
        out[0] = (dbg_place_t){number, true, OVERLAY_NONE, 0};
        why[0] = 0;
        return 1;
    }
    size_t inner = len - 6;
    const char *name = trimmed(at + 5, &inner);
    const int count = symbol_places(name, inner, out, max, why, why_size);
    if (count && out[0].xram)
        return count;
    *refused = count > 0;
    if (count)
        snprintf(why, why_size, "'%.*s' is not in XRAM", (int)inner, name);
    else
        why[0] = 0;
    return 0;
}

int dbg_places(const char *text, dbg_place_t *out, int max, char *why, size_t why_size)
{
    size_t len = strlen(text);
    const char *at = trimmed(text, &len);
    uint16_t number;
    bool refused = false;
    why[0] = 0;
    int count = named_places(at, len, out, max, &refused, why, why_size);
    if (count || refused)
        return count;
    /* A place and a number of bytes from it. */
    for (size_t i = len; i-- > 1;)
        if ((at[i] == '+' || at[i] == '-') && typed_number(at + i + 1, len - i - 1, 10, &number))
        {
            size_t before = i;
            const char *name = trimmed(at, &before);
            count = named_places(name, before, out, max, &refused, why, why_size);
            for (int k = 0; k < count; k++)
            {
                out[k].addr = (uint16_t)(at[i] == '+' ? out[k].addr + number : out[k].addr - number);
                out[k].size = out[k].size ? 1 : 0;
            }
            if (count || refused)
                return count;
            break;
        }
    if (typed_number(at, len, 16, &number))
    {
        out[0] = (dbg_place_t){number, false, OVERLAY_NONE, 0};
        why[0] = 0;
        return 1;
    }
    if (!why[0])
        snprintf(why, why_size, "'%s' is no address", text);
    return 0;
}

/* One that was made from a symbol which overlays that take turns have is in
 * each of them: its other places join it. */
static int in_each(int id)
{
    const dbg_bp_t *bp = dbg_bp_find(id);
    dbg_place_t places[PLACES];
    char why[128];
    const int count = bp->name ? dbg_places(bp->name, places, PLACES, why, sizeof why) : 0;
    for (int k = 0; count > 1 && k < count; k++)
        if (places[k].overlay != bp->overlay)
            dbg_bp_also(id, places[k].addr, places[k].overlay);
    return id;
}

/* The same, and a new one is offered to the editor. Where the editor has one
 * of a line on that instruction already, that is the one. */
static int window_run(uint16_t addr, int overlay, const char *from)
{
    for (int i = first_at(addr); i < g_count && g_list[i]->addr == addr; i++)
        if (g_list[i]->kind == DBG_BP_RUN && g_list[i]->origin == DBG_BP_SOURCE && g_list[i]->overlay == overlay)
            return g_list[i]->of ? g_list[i]->of : g_list[i]->id;
    const int id = window_run_add(addr, overlay, from);
    return id < 0 ? -id : offered(in_each(id));
}

/* The overlay whose code is at an address now. */
static int overlay_at(uint16_t addr)
{
    program_where_t w;
    program_where(addr, &w);
    return w.overlay;
}

/* Takes a breakpoint away for the overlay, with its other places. The editor
 * is told of one of its own, and one that it cannot be told of stays. */
static bool take_away(int id)
{
    const dbg_bp_t *bp = dbg_bp_find(id);
    if (bp && bp->of && dbg_bp_find(bp->of))
        bp = dbg_bp_find(bp->of);
    if (!bp || !dbg_bp_removable(bp) || (bp->origin != DBG_BP_WINDOW && !g_editor.removed(bp->id)))
        return false;
    dbg_bp_remove(bp->id);
    return true;
}

bool dbg_bp_click(uint16_t addr)
{
    bool stays = false, removed = false;
    for (int i = first_at(addr); i < g_count && g_list[i]->addr == addr; i++)
    {
        if (!runs_here(g_list[i]))
            continue;
        if (take_away(g_list[i]->id))
        {
            /* Its other places went with it, so the table is read again. */
            removed = true;
            stays = false;
            i = first_at(addr) - 1;
        }
        else
            stays = true;
    }
    if (removed)
        return true;
    if (stays)
        return false;
    window_run(addr, overlay_at(addr), NULL);
    return true;
}

static int window_value(int kind, bool in_xram, uint16_t addr, int overlay, int compare, int val, const char *from)
{
    dbg_bp_t bp = {0};
    bp.kind = (uint8_t)kind;
    bp.origin = DBG_BP_WINDOW;
    bp.enabled = bp.placed = true;
    bp.xram = in_xram;
    bp.addr = addr;
    bp.overlay = overlay;
    bp.compare = (uint8_t)compare;
    bp.val = val;
    bp.width = kind == DBG_BP_WORD ? 2 : 1;
    bp.name = (char *)from;
    return in_each(dbg_bp_add(&bp));
}

int dbg_bp_window_add(int kind, uint16_t addr, int overlay, int compare, int val, const char *from)
{
    if (kind == DBG_BP_RUN)
        return window_run(addr, from ? overlay : overlay_at(addr), from);
    return window_value(kind, false, addr, overlay, compare, val, from);
}

int dbg_bp_window_add_xram(int kind, uint16_t addr, int overlay, int compare, int val, const char *from)
{
    return window_value(kind, true, addr, overlay, compare, val, from);
}

static int window_access(bool in_xram, uint16_t addr, int overlay, uint16_t width, bool read, bool write, const char *from)
{
    dbg_bp_t bp = {0};
    bp.kind = DBG_BP_ACCESS;
    bp.origin = DBG_BP_WINDOW;
    bp.enabled = bp.placed = true;
    bp.xram = in_xram;
    bp.addr = addr;
    bp.overlay = overlay;
    bp.width = width ? width : 1;
    bp.read = read;
    bp.write = write;
    bp.name = (char *)from;
    return in_each(dbg_bp_add(&bp));
}

int dbg_bp_window_access(uint16_t addr, int overlay, uint16_t width, bool read, bool write, const char *from)
{
    return window_access(false, addr, overlay, width, read, write, from);
}

int dbg_bp_window_access_xram(uint16_t addr, int overlay, uint16_t width, bool read, bool write, const char *from)
{
    return window_access(true, addr, overlay, width, read, write, from);
}

/* The places of a line of the source, up to as many as fit, and how many. */
static int line_places(const char *file, int line, uint16_t *addrs, int *overlays)
{
    return dwarf_line_src_places(program_lines(), file, line, addrs, overlays, PLACES);
}

/* The base name of a file and a line: "main.c:27". */
static void line_name(const char *file, int line, char *out, size_t size)
{
    const char *base = strrchr(file, '/');
    snprintf(out, size, "%s:%d", base ? base + 1 : file, line);
}

int dbg_bp_window_line(const char *file, int line)
{
    uint16_t addrs[PLACES];
    int overlays[PLACES];
    const int places = line_places(file, line, addrs, overlays);
    if (!places)
        return 0;
    char name[300];
    line_name(file, line, name, sizeof name);
    int id = window_run_add(addrs[0], overlays[0], name);
    if (id < 0)
        return -id;
    dbg_bp_t *bp = dbg_bp_find(id);
    bp->file = copy_of(file);
    bp->line = line;
    for (int k = 1; k < places; k++)
        dbg_bp_also(id, addrs[k], overlays[k]);
    return offered(id);
}

bool dbg_bp_window_switch(int id, bool on)
{
    const dbg_bp_t *first = dbg_bp_find(id);
    if (!first || first->origin != DBG_BP_WINDOW)
        return false;
    if (first->of)
        id = first->of;
    for (int i = 0; i < g_count; i++)
        if (g_list[i]->id == id || g_list[i]->of == id)
        {
            dbg_bp_t *bp = g_list[i];
            count(bp, -1);
            bp->enabled = on;
            count(bp, 1);
            index_address(bp->addr);
        }
    return true;
}

bool dbg_bp_window_remove(int id) { return take_away(id); }

void dbg_program_opened(void)
{
    /* Placing one moves it in the table, so they are found by their ids. */
    for (int id = 1; id <= g_last_id; id++)
    {
        dbg_bp_t *bp = dbg_bp_find(id);
        if (!bp || bp->origin != DBG_BP_WINDOW || bp->of || !bp->name)
            continue;
        if (bp->file)
        {
            uint16_t addrs[PLACES];
            int overlays[PLACES];
            const int places = line_places(bp->file, bp->line, addrs, overlays);
            dbg_bp_place(id, places > 0, places ? addrs[0] : bp->addr, places ? overlays[0] : OVERLAY_NONE);
            for (int k = 1; k < places; k++)
                dbg_bp_also(id, addrs[k], overlays[k]);
            continue;
        }
        dbg_place_t places[PLACES];
        char why[128];
        int count = dbg_places(bp->name, places, PLACES, why, sizeof why);
        /* No instruction runs in XRAM. */
        if (count && bp->kind == DBG_BP_RUN && places[0].xram)
            count = 0;
        if (count)
            bp->xram = places[0].xram;
        dbg_bp_place(id, count > 0, count ? places[0].addr : bp->addr, count ? places[0].overlay : OVERLAY_NONE);
        for (int k = 1; k < count; k++)
            dbg_bp_also(id, places[k].addr, places[k].overlay);
        /* What is so already does not stop it. */
        bp->was = (bp->kind == DBG_BP_BYTE || bp->kind == DBG_BP_WORD) && holds(bp);
    }
}

void dbg_interrupt(bool nmi)
{
    for (int i = 0; i < g_count; i++)
        if (g_list[i]->kind == (nmi ? DBG_BP_NMI : DBG_BP_IRQ) && g_list[i]->enabled)
            g_list[i]->due = g_due = true;
}

void dbg_add_breakpoint(uint16_t a) { window_run_add(a, OVERLAY_NONE, NULL); }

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
 * value comes to be so, and not for as long as it stays so. For one on a
 * symbol of an overlay that is while the overlay is loaded, as the writes
 * that were reported tell. */
static void look_at_values(void)
{
    bool looked = false;
    for (int i = 0; i < g_on_memory_count; i++)
        if (g_on_memory[i]->kind != DBG_BP_ACCESS)
        {
            dbg_bp_t *bp = g_on_memory[i];
            if (bp->overlay != OVERLAY_NONE && !looked)
            {
                program_look_reported();
                looked = true;
            }
            const bool is = holds(bp);
            if (is && !bp->was && bp->enabled)
                bp->due = g_due = true;
            bp->was = is;
        }
}

/* Whether one of the breakpoints whose memory was read or written stops. One
 * on a symbol of an overlay counts only while that is loaded: the bytes there
 * are another's at any other time. */
static bool access_stops(uint16_t pc)
{
    bool stops = false, looked = false;
    for (int i = 0; i < g_count; i++)
        if (g_list[i]->due && g_list[i]->kind == DBG_BP_ACCESS)
        {
            g_list[i]->due = false;
            if (g_list[i]->overlay != OVERLAY_NONE && !looked)
            {
                program_look();
                looked = true;
            }
            if (dbg_bp_loaded(g_list[i]))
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
        if (bp->kind == DBG_BP_ACCESS && !bp->xram && armed(bp) && (is_write ? bp->write : bp->read) &&
            addr >= bp->addr && addr < (uint32_t)bp->addr + bp->width)
            bp->due = g_data_pending = true;
    }
}

void dbg_xram_access(uint16_t addr, bool is_write)
{
    for (int i = 0; i < g_on_memory_count; i++)
    {
        dbg_bp_t *bp = g_on_memory[i];
        if (bp->kind == DBG_BP_ACCESS && bp->xram && armed(bp) && (is_write ? bp->write : bp->read) &&
            addr >= bp->addr && addr < (uint32_t)bp->addr + bp->width)
            bp->due = g_data_pending = true;
    }
}

void (*dbg_xram_written_told)(uint16_t addr, uint32_t n);

void dbg_xram_written(uint16_t addr, uint32_t n)
{
    if (dbg_xram_written_told)
        dbg_xram_written_told(addr, n);
    if (!dbg_watch_armed || !g_active)
        return;
    for (int i = 0; i < g_on_memory_count; i++)
    {
        dbg_bp_t *bp = g_on_memory[i];
        if (bp->kind == DBG_BP_ACCESS && bp->xram && armed(bp) && bp->write &&
            bp->addr < addr + n && addr < (uint32_t)bp->addr + bp->width)
            bp->due = g_data_pending = true;
    }
}
