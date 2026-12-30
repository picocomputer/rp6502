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

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

void prof_start(void); /* clears the counts and counts from the next instruction */
void prof_stop(void);  /* the counts stay */
bool prof_is_on(void);

/* Called when the names of the program change. What was counted under the old ones
 * is gone, and a profile that is on begins again. */
void prof_program(void);

/* One line for each instruction that ran while the profile was on, in rising
 * address order:
 *
 *   4003 120 119 356 castle draw src/castle.asm:41
 *
 * the address in hex, the times it ran, the times a branch was taken, its cycles,
 * and the overlay, the function and the source line. A - is where there is
 * none. */
void prof_write(FILE *out);

/* Called by bus.c after each cycle while the profile is on, with the bus as
 * the cycle left it. fetch is true on an opcode fetch cycle (W65C02_SYNC). */
void prof_cycle(uint16_t addr, uint8_t data, bool fetch);

/* Called by bus_goto(), which drops the instruction that was fetched and fetches
 * another. */
void prof_goto(uint16_t addr, uint8_t data);

#endif /* _CORE_DAP_PROF_H_ */
