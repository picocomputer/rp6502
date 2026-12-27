/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * A branch profile of the 6502: for each relative branch, by its address, how
 * many times it ran and how many of those it was taken. It is the host's, like
 * a debug session, and is called with the machine held.
 */

#ifndef _CORE_DAP_PROF_H_
#define _CORE_DAP_PROF_H_

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

void prof_start(void); /* clears the counts and counts from the next instruction */
void prof_stop(void);  /* the counts stay */
bool prof_is_on(void);

/* One line for each branch that ran while the profile was on, in rising
 * address order: "AAAA E T", the address as four hex digits, then how many
 * times it ran and how many of those it was taken, in decimal. */
void prof_write(FILE *out);

/* Called by bus.c after each cycle while the profile is on, with the bus as
 * the cycle left it. fetch is true on an opcode fetch cycle (W65C02_SYNC). */
void prof_cycle(uint16_t addr, uint8_t data, bool fetch);

#endif /* _CORE_DAP_PROF_H_ */
