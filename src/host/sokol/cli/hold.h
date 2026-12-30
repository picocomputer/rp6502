/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_HOLD_H_
#define _HOST_SOKOL_CLI_HOLD_H_

#include <stdbool.h>
#include <stdint.h>

/* The 6502 held between two instructions for a script, with the debugger's engine
 * (core/dap/dbg.h), beside a user's debug session or without one. Each of these asks
 * for something that happens while the machine runs, and hold_done says when it did:
 * the 6502 then stands until hold_go(). */

void hold_reset(void);

/* At the next instruction, or where it stands. */
void hold_next(void);

/* At an address, once the overlay is loaded, unless that is OVERLAY_NONE. */
void hold_at(uint16_t addr, int overlay);

/* After a routine, called as a jsr does, with these in A, X and Y, where -1 is what
 * is there. The registers are then those of the routine. The program goes on with its
 * own, whoever lets it. */
void hold_call(uint16_t addr, const int registers[3]);

/* What was asked for does not happen any more. After a call the program is where it
 * was, once hold_done says so. */
void hold_give_up(void);

bool hold_done(void);

/* The machine runs on. */
void hold_go(void);

/* The program has its own registers again after a call. */
void hold_put_back(void);

/* The 6502 stands where someone else stopped it, such as a breakpoint of the user. */
bool hold_taken(void);

typedef enum
{
    HOLD_PC,
    HOLD_A,
    HOLD_X,
    HOLD_Y,
    HOLD_SP,
    HOLD_P,
} hold_register_t;

/* Sets a register, while the 6502 stands. After a call the program keeps it too. */
void hold_set(hold_register_t which, uint16_t value);

#endif /* _HOST_SOKOL_CLI_HOLD_H_ */
