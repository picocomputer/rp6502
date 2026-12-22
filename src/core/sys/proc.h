/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * How this machine starts a program, which is the half of core/api/proc.h that
 * every machine implements differently. This one loads straight into sram[],
 * because on this machine sram[] is the RAM the 6502 runs out of.
 */

#ifndef _CORE_SYS_PROC_H_
#define _CORE_SYS_PROC_H_

#include "core/api/proc.h"
#include "core/sys/sst.h"
#include <stdbool.h>
#include <stdint.h>

/* Starts a program: stops the outgoing one, loads the new image into RAM,
 * mounts its SAVE: (osal/fat/save.h), sets its argv, and requests that the
 * machine run.
 *
 * argc < 0 keeps the argv that the outgoing program wrote before it stopped,
 * which is what an exec needs, and loads rom, which is that argv[0], made
 * absolute; EXEC (core/api/proc.c) has already refused one on SAVE:, and
 * any while SAVE: was the current drive.
 * Returns false with the machine stopped, after printing the reason on the
 * console, when the argv does not fit, the load fails, or the program's .sav
 * cannot be mounted: rom_load writes records into RAM as it reads them, so
 * a failed load may already have overwritten the program that was running.
 *
 * It returns once the run is requested, before the machine starts, so a
 * caller inside a driver pass lets that pass commit the request, and a host
 * outside one calls sys_commit itself. */
#define PROC_REFILL 0x01 /* fill sram and xram first: a fresh machine, not a program change */
bool proc_boot(const char *rom, int argc, char *const *args, unsigned flags);

/* The stop before a start by name, which is not the running program's child:
 * its chain ends there, launcher, open files, type-ahead and paste, with any
 * exec it had queued. What was typed while no program ran is dropped too.
 * proc_boot does it for argc >= 0, and a debugger launch, which starts its
 * program through an exec, does it first. */
void proc_start_by_name(void);

/* The line that the last proc_boot printed on the console, or "" when that
 * proc_boot succeeded. */
const char *proc_boot_error(void);

/* Seed a program's argv without starting it: its own path, made absolute
 * unless it is a ':name' on the null drive, then the args. False when they
 * do not fit. */
bool proc_set_argv(const char *rom, int argc, char *const *args);

/* Whether proc_set_argv would accept these. It only measures, so it may be
 * called from a thread other than the one running the machine. */
bool proc_argv_fits(const char *rom, int argc, char *const *args);

#if RP6502_HAS_EXEC
/* Ask for an exec of what argv[0] names. The 6502 stops here, but the load
 * waits for proc_exec_task, a TASK_FATFS, so a program's RAM is never
 * written over from inside the syscall that asked for it. proc_exec_inflight
 * answers true until the load has happened. A machine with no exec
 * (RP6502_HAS_EXEC 0) has none of the queue. */
void proc_exec_request(void);

void proc_exec_init(void);
void proc_exec_task(void);
#endif

/* The program is gone and nothing is on its way: not running, with no exec
 * or launcher relaunch queued. */
bool proc_exited(void);

/* Whether an exec is on its way. core/api/proc.h's chain and core/api/arg.h's
 * argv are their own rows. */
extern const sst_table_t proc_sst;

#if RP6502_HAS_EXEC
/* A break cancels an exec or relaunch still queued, which ends the chain. */
void proc_exec_break(void);

/* After a failed savestate load: no exec queued. */
void proc_reset(void);
#endif

/* The host is closing the machine. It ends the session the way a break does,
 * so no launcher relaunches into a machine that is going away. */
void proc_shutdown(void);

#if RP6502_HAS_EXEC
#define PROC_EXEC_ROWS                                         \
    INIT(proc_exec_init)                                       \
    TASK_FATFS(proc_exec_task)                                 \
    BREAK(proc_exec_break)                                     \
    RESET(proc_reset)
#else
#define PROC_EXEC_ROWS
#endif

#define PROC_DRIVER DRIVER(                                    \
    PROC_EXEC_ROWS                                             \
    RUN(proc_run)                                              \
    STOP(proc_stop)                                            \
    SST("PROC", proc))

#endif /* _CORE_SYS_PROC_H_ */
