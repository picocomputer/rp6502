/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_API_DIR_H_
#define _CORE_API_DIR_H_

#include "osal/dir.h"
#include "core/sys/sst.h"

void dir_run(void);
void dir_stop(void);
void dir_reset(void);

/* CHDIR, and the only way the current drive (std_cur, core/api/std.h)
 * changes: a path with a drive name that its drive accepts makes that drive
 * current, as well as moving its working directory. Everything on a machine
 * that changes the working directory comes through here, so the current
 * drive never drifts from what the drive itself holds. */
bool dir_chdir(const char *path, api_errno *err);

/* The boot drive current again, the last row of the STD table, as when the
 * machine came up. At the END of a chain, since a chain leaves a drive that
 * goes with the program, as SAVE: does, so the next program started by name
 * begins on the machine's own drive. */
void dir_boot_drive(void);

bool dir_api_stat(void);
bool dir_api_opendir(void);
bool dir_api_readdir(void);
bool dir_api_closedir(void);
bool dir_api_telldir(void);
bool dir_api_seekdir(void);
bool dir_api_rewinddir(void);
bool dir_api_remove(void);
bool dir_api_rename(void);
bool dir_api_chmod(void);
bool dir_api_utime(void);
bool dir_api_mkdir(void);
bool dir_api_chdir(void);
bool dir_api_getcwd(void);
bool dir_api_setlabel(void);
bool dir_api_getlabel(void);
bool dir_api_getfree(void);

extern const sst_table_t dir_sst;

/* A failed savestate load closes every directory either machine had open
 * and zeroes the entry counts, as a program start does, so no handle is held
 * while the machine waits for one. It leaves no program, so it makes the
 * boot drive current again, as the END of a chain does: the cwd rows it got
 * through before it failed may have made SAVE: current. */
#define DIR_DRIVER DRIVER(                                  \
    RUN(dir_run)                                            \
    STOP(dir_stop)                                          \
    END(dir_boot_drive)                                     \
    RESET(dir_reset)                                        \
    SST("DIR_", dir))

#endif /* _CORE_API_DIR_H_ */
