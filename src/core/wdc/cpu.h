/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_WDC_CPU_H_
#define _CORE_WDC_CPU_H_

#include "core/sys/sst.h"
#include <stdbool.h>
#include <stdint.h>

/* w65c02_init returns a pin mask with RES asserted, so the cycles after this
 * run the reset sequence and fetch the vector at $FFFC/$FFFD. */
void cpu_reset(void);

/* Advance one PHI2 cycle. data is in and out: a write cycle drives it, and a
 * read cycle takes what the bus supplies. */
void cpu_tick(uint16_t *addr, bool *read, uint8_t *data, bool irq);

/* What becomes of the opcode that the last tick fetched. WAI and STP fetch the one
 * after them again in each cycle that they hold the 6502, and an interrupt drops
 * the opcode it comes on, which is fetched again after the RTI. */
typedef enum
{
    CPU_FETCH_NONE, /* it fetched none */
    CPU_FETCH_HELD,
    CPU_FETCH_DROPPED,
    CPU_FETCH_RUNS,
} cpu_fetch_t;

/* irq is what the next tick gets. pc and sp are set on every fetch. */
cpu_fetch_t cpu_fetch(uint16_t *pc, uint8_t *sp, bool irq);

typedef enum
{
    CPU_HOLD_NONE,
    CPU_HOLD_WAI,
    CPU_HOLD_STP,
} cpu_hold_t;

cpu_hold_t cpu_hold(void);

/* The next instruction is the one at pc, once hold lets the 6502 go on. Only
 * between instructions, where the last tick fetched an opcode; the bus has to give
 * the one at pc (bus_goto). */
void cpu_goto(uint16_t pc, cpu_hold_t hold);

uint64_t cpu_dbg_pins(void);

/* The debug code casts this to w65c02_t*, which is why the chip header does
 * not have to be included here. */
void *cpu_chip(void); /* w65c02_t* */

extern void (*cpu_dbg_cycle_cb)(uint64_t pins);

extern const sst_table_t cpu_sst;

#define CPU_DRIVER DRIVER(                                  \
    SST("CPU_", cpu))

#endif /* _CORE_WDC_CPU_H_ */
