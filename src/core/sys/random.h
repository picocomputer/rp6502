/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The program's random numbers. random.c is the generator of every machine
 * that has to repeat a stream, from a seed the user gives or from a savestate
 * that a frontend replays, and of one with no random hardware to draw from.
 * It is written once so two machines given the same seed answer with the same
 * stream. Any other may leave random.c out and define sys_random alone, as
 * the Pico does over its hardware. Thirty-two bits because that is all
 * anyone reads: the 6502's lrand syscall masks the result to 31 bits.
 */

#ifndef _CORE_SYS_RANDOM_H_
#define _CORE_SYS_RANDOM_H_

#include "core/sys/driver.h"
#include "core/sys/sst.h"
#include <stddef.h>
#include <stdint.h>

uint32_t sys_random(void);

/* A stream of its own, for something that must not disturb the one above. The
 * memory fills use these, so a 64 KB wipe cannot move what a seeded program
 * sees. */
uint32_t sys_random_step(uint32_t *state);

/* len bytes of that stream, a word at a time. len must be a multiple of four,
 * because the last word is written whole. */
void sys_random_fill(void *dst, size_t len, uint32_t *state);

void sys_random_seed(void);

/* Restarts the stream of sys_random from seed. */
void sys_random_set(uint32_t seed);

extern const sst_table_t random_sst;

#define RANDOM_DRIVER DRIVER(                                        \
    SST("RAND", random))

#endif /* _CORE_SYS_RANDOM_H_ */
