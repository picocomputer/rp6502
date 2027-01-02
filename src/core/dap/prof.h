/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A profile of the 6502: how often each instruction ran, how many cycles that
 * took, and for a relative branch how often it was taken. The instructions of an
 * overlay are counted apart from those of another at the same address. It is the
 * host's, like a debug session, and is called with the machine held.
 */

#ifndef _CORE_DAP_PROF_H_
#define _CORE_DAP_PROF_H_

#include "core/wdc/cpu.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

void prof_start(void); /* clears the counts and counts from the next instruction */
void prof_stop(void);  /* the counts stay */
bool prof_is_on(void);

/* Called when the names of the program change. What was counted under the old ones
 * is gone, and a profile that is on begins again. */
void prof_program(void);

/* A list of Python with a dict for each instruction that ran while the profile was on, in
 * rising address order:
 *
 *   {"address": 16387, "runs": 120, "taken": 119, "cycles": 356, "overlay": "castle",
 *    "function": "draw", "line": "src/castle.asm:41"}
 *
 * the times it ran, the times a branch was taken, its cycles, and where it is in the
 * source. None is where there is none. */
void prof_write(FILE *out);

/* The counts of one instruction that ran while the profile was on. */
typedef struct
{
    uint16_t addr;
    int overlay; /* OVERLAY_NONE when it is in none */
    uint64_t runs, taken, cycles;
    bool branch; /* taken counts */
} prof_row_t;

/* Calls each for every such instruction, in rising address order: what
 * prof_write writes. */
void prof_each(void (*each)(void *user, const prof_row_t *row), void *user);

/* Called by bus.c after each cycle while the profile is on, with the bus as
 * the cycle left it. */
void prof_cycle(uint16_t addr, uint8_t data, cpu_fetch_t fetch);

/* Called by bus_goto(), which drops the instruction that was fetched and fetches
 * another. */
void prof_goto(uint16_t addr, uint8_t data, cpu_fetch_t fetch);

#endif /* _CORE_DAP_PROF_H_ */
