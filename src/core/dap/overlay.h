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
    bool loaded; /* as of the last overlays_look() */
    uint32_t unit, cie; /* where it begins in .debug_info and .debug_frame */
    overlay_part_t *parts;
    int nparts;
} overlay_t;

typedef struct
{
    overlay_t *at;
    int count;
    int16_t *of_section; /* the overlay of each section */
    bool *xram;          /* whether each section is in XRAM */
    int nsections;
} overlays_t;

void overlays_load(overlays_t *ov, const elf_image *im);
void overlays_free(overlays_t *ov);

/* The overlay that a unit, a CIE or a section belongs to, or OVERLAY_NONE. */
int overlays_of_unit(const overlays_t *ov, uint32_t offset);
int overlays_of_cie(const overlays_t *ov, uint32_t offset);
int overlays_of_section(const overlays_t *ov, int section);

/* Finds out what is loaded, from the memory as it is. */
void overlays_look(overlays_t *ov, const uint8_t *ram, const uint8_t *xram);

/* The overlay that is loaded at an address of RAM, or OVERLAY_NONE. */
int overlays_at(const overlays_t *ov, uint16_t addr);
bool overlay_covers(const overlay_t *o, uint16_t addr);

/* The same, for code that runs at pc: it looks at everything only when the bytes
 * there are not those of what was loaded. */
void overlays_look_at(overlays_t *ov, uint16_t pc, const uint8_t *ram, const uint8_t *xram);

/* Whether what is in an overlay, or in none, is in memory. */
static inline bool overlays_visible(const overlays_t *ov, int overlay)
{
    return overlay < 0 || ov->at[overlay].loaded;
}

#endif /* _CORE_DAP_OVERLAY_H_ */
