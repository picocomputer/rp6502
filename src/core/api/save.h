/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_API_SAVE_H_
#define _CORE_API_SAVE_H_

/* SAVE: as one flat folder of saves, which the Pocket has. The MiSTer
 * names this row too, but its fs_save_open fails every open with ENODEV,
 * as on a drive the machine lacks, so it has no working SAVE: yet. The
 * Pico, the desktop emulators, the web build and the libretro core have
 * SAVE: as a FatFs volume instead (osal/fat/save.h). The name rules are
 * the same on every machine that has this folder, so a name that opens on
 * one opens on all of them. fs_save_open in each host opens the file for
 * a name, and the filesystem row's functions (SAVE_DRIVER below) handle
 * every call after the open. */

#include "core/api/api.h"
#include "osal/fs.h"
#include <stdbool.h>
#include <stdint.h>

#define SAVE_NAME_MAX 32

bool save_std_handles(const char *path);

/* path starts with SAVE: in any case. One separator after the colon is
 * dropped, so SAVE:/x and SAVE:x name the same file. A name outside the rules
 * fails with API_EINVAL. */
int save_std_open(const char *path, uint8_t flags, api_errno *err);

/* fs_save_open opens name in the SAVE: folder, which is fixed. save_std_open
 * has already checked name against the rules above. The descriptor is one
 * the fs_std_ functions accept. */
int fs_save_open(const char *name, uint8_t flags, api_errno *err);

#define SAVE_DRIVER DRIVER(          \
    STD(.handles = save_std_handles, \
        .open = save_std_open,       \
        .close = fs_std_close,       \
        .read = fs_std_read,         \
        .write = fs_std_write,       \
        .sync = fs_std_sync,         \
        .lseek = fs_std_lseek,       \
        .file = true,                \
        .refuses_exec = true)        \
    STD_SST(.ident = fs_std_ident,   \
            .reopen = fs_std_reopen, \
            .resumes_writes = false))

#endif /* _CORE_API_SAVE_H_ */
