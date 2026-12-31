/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The overlays of a program: code that is loaded in turn at the same addresses.
 * .mos.memory of its ELF says what each one is (Elf.add_memory in rp6502.py).
 * Nothing tells the emulator that a program loaded one, so it looks: the overlay
 * of a region is the one whose bytes are most like those in memory. Code that
 * modifies itself changes few bytes, and another overlay is different in most.
 *
 * While the debugger or the profiler is on, bus.c reports each write, which keeps
 * the number of bytes that are the same true without another look at them all.
 */

#ifndef _CORE_DAP_OVERLAY_H_
#define _CORE_DAP_OVERLAY_H_

#include "core/dap/dwarf_elf.h"
#include <stdbool.h>
#include <stdint.h>

#define OVERLAY_NONE -1 /* what is not in an overlay */

typedef struct
{
    uint8_t *bytes;
    uint16_t addr;
    uint32_t size;
} overlay_part_t;

typedef struct
{
    char *name;
    char *region;
    bool xram;
    bool loaded; /* as of the last look */
    int first;   /* of the overlays of its region */
    uint32_t size, same; /* its bytes, and how many of them are in memory */
    uint32_t unit, cie; /* where it begins in .debug_info and .debug_frame */
    overlay_part_t *parts;
    int nparts;
} overlay_t;

/* What was seen of RAM. */
typedef struct
{
    bool behind;  /* RAM changed with no report of it */
    bool changed; /* same did, and loaded does not follow it yet */
    bool shared[0x10000]; /* whether an overlay can be at an address */
    uint8_t ram[0x10000]; /* where one can be */
} overlays_seen_t;

typedef struct
{
    overlay_t *at;
    int count;
    int16_t *of_section; /* the overlay of each section */
    bool *xram;          /* whether each section is in XRAM */
    char **regions;      /* the region of each section, NULL for none */
    int nsections;
    overlays_seen_t *seen; /* NULL without overlays */
} overlays_t;

void overlays_load(overlays_t *ov, const elf_image *im);
void overlays_free(overlays_t *ov);

/* The overlay that a unit, a CIE or a section belongs to, or OVERLAY_NONE. */
int overlays_of_unit(const overlays_t *ov, uint32_t offset);
int overlays_of_cie(const overlays_t *ov, uint32_t offset);
int overlays_of_section(const overlays_t *ov, int section);
const char *overlays_region_of_section(const overlays_t *ov, int section);

/* Finds out what is loaded, from the memory as it is. */
void overlays_look(overlays_t *ov, const uint8_t *ram, const uint8_t *xram);

/* The overlay that is loaded at an address of RAM, or OVERLAY_NONE. */
int overlays_at(const overlays_t *ov, uint16_t addr);
bool overlay_covers(const overlay_t *o, uint16_t addr);

/* The same, for code that runs at pc: it looks at everything only when RAM changed
 * with no report of it. */
void overlays_look_at(overlays_t *ov, uint16_t pc, const uint8_t *ram, const uint8_t *xram);

/* A write to RAM, and that there were some which nobody reports. */
void overlays_wrote(const overlays_t *ov, uint16_t addr, uint8_t data);
static inline void overlays_unseen(const overlays_t *ov)
{
    if (ov->seen)
        ov->seen->behind = true;
}

/* Whether an overlay can be at an address of RAM. */
static inline bool overlays_shared(const overlays_t *ov, uint16_t addr)
{
    return ov->seen && ov->seen->shared[addr];
}

/* Whether what is in an overlay, or in none, is in memory. */
static inline bool overlays_visible(const overlays_t *ov, int overlay)
{
    return overlay < 0 || ov->at[overlay].loaded;
}

#endif /* _CORE_DAP_OVERLAY_H_ */
