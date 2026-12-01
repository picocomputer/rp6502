/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* What a machine is, to core: a list of drivers and a run state. The list is
 * the machine's own, RP6502_MACH_DRIVERS in its drivers.h, and a row of it is
 * shaped by core/sys/driver.h. Each machine keeps the rest of its loop in its
 * own host directory. */

#ifndef _CORE_SYS_SYS_H_
#define _CORE_SYS_SYS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/sys/driver.h"

void sys_init(void);

/* One pass of this machine's driver tasks, in list order. A machine's loop
 * calls it, then sys_commit. */
void sys_task(void);

/* What a blocking wait calls while its transfer completes: the TASK_PUMPED
 * and TASK_ALWAYS tasks, without the TASK_FATFS ones, which call FatFs and so
 * would re-enter it. Once flashing starts, only the TASK_ALWAYS ones. */
void sys_pump(void);

/* Starts flashing: from here on, sys_pump runs only the TASK_ALWAYS tasks.
 * Then the FLASHING hooks run, in reverse order, from flash still intact.
 * There is no way back; the RIA reboots or locks up. */
void sys_set_flashing(void);

/* False only when the machine is fully stopped. True while a start is armed,
 * while the 6502 runs, and while a stop still owes its drivers their fan-out
 * -- that last one is no longer a running 6502, sys_stop having put RESB down
 * before it moved the state, but it is still a machine nothing may print over
 * or load a program into. */
bool sys_active(void);

/* True while a program can be running: from the commit of a run until the
 * next stop is requested. */
bool sys_running(void);

/* The LAUNCH walk (core/sys/driver.h), for a program whose ROM is loaded and
 * whose argv[0] is argv0, before sys_run: NULL when every row lets it
 * start, or the console's line of the first that does not. Each machine's
 * start of a program calls it (core/sys/proc.c, the Pico's mon/rom.c,
 * host/fpga/sw/fpga_main.c), and on a refusal prints the line and does not
 * start the program. */
const char *sys_launch(const char *argv0);

void sys_run(void);
void sys_stop(void);

/* The END walk: the exec chain is over, or a launcher is about to start
 * again from nothing. proc_chain_end runs it, so it comes after the stop of
 * the program that ended the chain. */
void sys_end(void);

/* Carry out whatever was requested: a start, a stop or a break. Never call it
 * from inside a driver walk, because tearing the machine down there would do
 * so under the driver that is mid-pass. */
void sys_commit(void);

void sys_break_request(void);

/* Perform a stop on the spot, and only a stop. For a driver that must put the
 * outgoing program away from inside a walk, because its RAM is about to be
 * written over. */
void sys_stop_now(void);

/* A savestate carries the run state, which is sys.c's own static and no
 * driver's. A load applies it before it loads the drivers, and applying it
 * fans out to nothing, since each driver that follows gets its own state back
 * and a run or stop would undo that.
 *
 * state is the enum in sys.c, 0 to 3. sys_latch_apply takes only stopped and
 * running, because starting and stopping still owe every driver a call.
 * held follows the state, a stopped machine holding the line and a running
 * one not; it is kept because it is a byte of the header. */
typedef struct
{
    uint8_t state;
    bool breaking;
    bool held;
} sys_latch_t;

/* Puts a machine whose state cannot be trusted back where a new program can
 * start: stopped, RESB low, and every driver's RESET hook run. A failed
 * savestate load calls it, because it leaves some drivers loaded, one partly
 * loaded and the rest as they were. No STOP, END or BREAK hook runs, since
 * those trust the state they tear down. */
void sys_reset(void);

void sys_latch_get(sys_latch_t *latch);
bool sys_latch_apply(const sys_latch_t *latch); /* false when it is not legal */

#endif /* _CORE_SYS_SYS_H_ */
