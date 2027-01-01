/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A branch is judged at the opcode fetch of the instruction that follows it:
 * taken when that fetch is at its target, not taken when it is at the address
 * after it. The offset is taken off the bus as the 6502 reads it, so the
 * profile reads no memory of its own, and code in the RIA's registers or code
 * that changes its own offset counts as it ran.
 *
 * The cycles that WAI and STP hold the 6502 are theirs. Those that the 6502 needs
 * to begin an interrupt are of no instruction.
 */

#include "core/dap/prof.h"
#include "core/dap/program.h"
#include "core/sys/sst.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static bool prof_on;

/* The instruction that runs, whose cycles are counted and whose outcome the next
 * fetch decides. */
typedef struct
{
    uint64_t runs, taken, cycles;
    bool branch;
} prof_count_t;
static prof_count_t *prof_at;
static bool prof_have_offset;
static unsigned prof_cycles; /* that the instruction has had */
static unsigned prof_len; /* of a branch, or 0 */
static uint16_t prof_next; /* the address after it */
static int8_t prof_offset;

/* The counts of what is in no overlay, and then of each overlay. An overlay's
 * begin at prof_low. */
static prof_count_t **prof_counts;
static uint16_t *prof_low;
static int prof_overlays;

/* A profile is the host's, so the savestate carries none of it. */
#define PROF_SST(X)                                         \
    X(SKIP, prof_on)                                        \
    X(SKIP, prof_at)                                        \
    X(SKIP, prof_have_offset)                               \
    X(SKIP, prof_cycles)                                    \
    X(SKIP, prof_len)                                       \
    X(SKIP, prof_next)                                      \
    X(SKIP, prof_offset)                                    \
    X(SKIP, prof_counts)                                    \
    X(SKIP, prof_low)                                       \
    X(SKIP, prof_overlays)
SST_TABLE(prof, PROF_SST)

static void prof_free(void)
{
    for (int i = 0; prof_counts && i <= prof_overlays; i++)
        free(prof_counts[i]);
    free(prof_counts);
    free(prof_low);
    prof_counts = NULL;
    prof_low = NULL;
}

void prof_start(void)
{
    prof_free();
    prof_at = NULL;
    const overlays_t *ov = program_overlays();
    prof_overlays = ov->count;
    prof_counts = calloc((size_t)prof_overlays + 1, sizeof *prof_counts);
    prof_low = calloc((size_t)prof_overlays + 1, sizeof *prof_low);
    if (!prof_counts || !prof_low || !(prof_counts[0] = calloc(0x10000, sizeof **prof_counts)))
        return;
    for (int i = 0; i < prof_overlays; i++)
    {
        uint32_t low = 0x10000, high = 0;
        for (int k = 0; k < ov->at[i].nparts; k++)
        {
            const overlay_part_t *part = &ov->at[i].parts[k];
            if (part->xram)
                continue;
            if (part->addr < low)
                low = part->addr;
            if (part->addr + part->size > high)
                high = part->addr + part->size;
        }
        if (low < high)
        {
            prof_low[i + 1] = (uint16_t)low;
            prof_counts[i + 1] = calloc(high - low, sizeof **prof_counts);
            if (!prof_counts[i + 1])
                return;
        }
    }
    prof_on = true;
}

void prof_program(void)
{
    const bool on = prof_on;
    prof_stop();
    prof_free();
    if (on)
        prof_start();
}

void prof_stop(void)
{
    prof_at = NULL;
    prof_on = false;
}

bool prof_is_on(void) { return prof_on; }

/* The length of a relative branch, whose offset is its last byte, or 0 for
 * any other opcode: BPL BMI BVC BVS BCC BCS BNE BEQ and BRA are two bytes,
 * BBR0-7 and BBS0-7 three. */
static inline unsigned prof_branch_len(uint8_t opcode)
{
    if ((opcode & 0x1F) == 0x10 || opcode == 0x80)
        return 2;
    if ((opcode & 0x0F) == 0x0F)
        return 3;
    return 0;
}

static prof_count_t *prof_count(uint16_t addr)
{
    const overlays_t *ov = program_overlays();
    if (overlays_shared(ov, addr))
    {
        program_look_at(addr);
        int overlay = overlays_at(ov, addr);
        if (overlay >= 0)
            return &prof_counts[overlay + 1][addr - prof_low[overlay + 1]];
    }
    return &prof_counts[0][addr];
}

void prof_cycle(uint16_t addr, uint8_t data, cpu_fetch_t fetch)
{
    if (fetch == CPU_FETCH_NONE || fetch == CPU_FETCH_HELD)
    {
        if (!prof_at)
            return;
        prof_at->cycles++;
        prof_cycles++;
        if (prof_len && addr == (uint16_t)(prof_next - 1))
        {
            prof_offset = (int8_t)data;
            prof_have_offset = true;
        }
        return;
    }
    if (prof_at && prof_len && prof_have_offset && addr == (uint16_t)(prof_next + prof_offset))
        prof_at->taken++;
    if (fetch == CPU_FETCH_DROPPED)
    {
        prof_at = NULL;
        return;
    }
    prof_at = prof_count(addr);
    prof_at->runs++;
    prof_at->cycles++;
    prof_cycles = 1;
    prof_len = prof_branch_len(data);
    prof_at->branch = prof_len != 0;
    prof_have_offset = false;
    prof_next = (uint16_t)(addr + prof_len);
}

void prof_goto(uint16_t addr, uint8_t data, cpu_fetch_t fetch)
{
    if (!prof_on)
        return;
    if (prof_at && prof_cycles == 1)
    {
        prof_at->runs--;
        prof_at->cycles--;
        prof_at = NULL;
    }
    prof_cycle(addr, data, fetch);
}

static void prof_text(FILE *out, const char *key, const char *text, int line)
{
    fprintf(out, ", \"%s\": ", key);
    if (!text)
    {
        fprintf(out, "null");
        return;
    }
    fputc('"', out);
    for (; *text; text++)
    {
        if (*text == '"' || *text == '\\')
            fputc('\\', out);
        fputc(*text, out);
    }
    if (line)
        fprintf(out, ":%d", line);
    fputc('"', out);
}

void prof_each(void (*each)(void *user, const prof_row_t *row), void *user)
{
    for (uint32_t a = 0; prof_counts && a < 0x10000; a++)
        for (int i = 0; i <= prof_overlays; i++)
        {
            const prof_count_t *c = prof_counts[i];
            if (!c || a < prof_low[i] || (i && !overlay_covers(&program_overlays()->at[i - 1], (uint16_t)a)) || !(c += a - prof_low[i])->runs)
                continue;
            const prof_row_t row = {(uint16_t)a, i - 1, c->runs, c->taken, c->cycles, c->branch};
            each(user, &row);
        }
}

/* What prof_write has to say between the rows. */
typedef struct
{
    FILE *out;
    const char *before;
} prof_writer_t;

static void prof_write_row(void *user, const prof_row_t *row)
{
    prof_writer_t *w = user;
    FILE *out = w->out;
    const char *file = NULL;
    int line = 0;
    const char *function = dwarf_line_func_in(program_lines(), row->addr, row->overlay);
    dwarf_line_src_in(program_lines(), row->addr, row->overlay, &file, &line);
    fprintf(out, "%s{\"address\": %u, \"runs\": %" PRIu64 ", \"taken\": ", w->before, (unsigned)row->addr, row->runs);
    if (row->branch)
        fprintf(out, "%" PRIu64, row->taken);
    else
        fprintf(out, "null");
    fprintf(out, ", \"cycles\": %" PRIu64, row->cycles);
    prof_text(out, "overlay", row->overlay >= 0 ? program_overlays()->at[row->overlay].name : NULL, 0);
    prof_text(out, "function", function, 0);
    prof_text(out, "line", file, line);
    fputc('}', out);
    w->before = ",\n ";
}

void prof_write(FILE *out)
{
    prof_writer_t w = {out, "["};
    prof_each(prof_write_row, &w);
    fprintf(out, *w.before == '[' ? "[]\n" : "]\n");
}
