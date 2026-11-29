/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _OSAL_FAT_FAT_H_
#define _OSAL_FAT_FAT_H_

/* A drive on FatFs, which any machine with FatFs volumes shares: the file
 * calls of an STD row (core/api/std.h) and the directory calls of
 * osal/dir.h. Every row on FatFs takes its files from one pool of FatFs file
 * objects, so a descriptor is an index in that pool whichever volume it is
 * on. A machine's diskio is its own. */

#include "core/api/api.h"
#include "core/api/std.h"
#include "fatfs/ff.h"
#include "machine.h"
#include <stdbool.h>
#include <stdint.h>

/* A machine that also loads ROMs from FatFs, the Pico, sets FAT_ROM_FIL 1
 * in its machine.h. The pool then holds one more file object, the ROM's,
 * which fat_rom_open opens and fat_std_open never hands out. */
#ifndef FAT_ROM_FIL
#define FAT_ROM_FIL 0
#endif

/* The files a program can have open on FatFs, and the descriptor of the ROM
 * file. */
#define FAT_FIL_MAX 8
#define FAT_DESC_ROM FAT_FIL_MAX

extern const struct drive_ops fat_drive;

/* Every drive name the rows before it decline: the FatFs volumes, and the
 * null drive. One that FatFs does not have fails there with ENODEV. */
bool fat_std_handles(const char *path);
int fat_std_open(const char *path, uint8_t flags, api_errno *err);
std_rw_result fat_std_close(int desc, api_errno *err);
std_rw_result fat_std_read(int desc, char *buf, uint32_t count, uint32_t *got, api_errno *err);
std_rw_result fat_std_write(int desc, const char *buf, uint32_t count, uint32_t *put, api_errno *err);
std_rw_result fat_std_sync(int desc, api_errno *err);
int fat_std_lseek(int desc, int8_t whence, int32_t off, int32_t *pos, api_errno *err);

#if FAT_ROM_FIL
/* Opens path for reading as the ROM file, FAT_DESC_ROM. */
int fat_rom_open(const char *path, api_errno *err);
#endif

/* A file object of the pool that no descriptor holds, or NULL. f_open takes
 * it and f_close gives it back. The Pico's monitor uses these while the 6502
 * is stopped. */
FIL *fat_fil_spare(void);

/* FatFs takes the first ':' anywhere in a path as the end of a drive name, and
 * a control character as the end of the path, so a path from a program is
 * checked against the rules of path_fat_ok in core/str/path.h before any
 * FatFs call. */
bool fat_path_ok(const char *path, api_errno *err);

/* True when path opens as a directory: a root, a bare drive name, which
 * f_opendir takes as the current directory of that drive, or any other
 * directory. */
bool fat_names_dir(const char *path);

/* A FatFs result in the API's words. */
api_errno fresult_to_api(unsigned fresult);

#define FAT_DRIVER DRIVER(            \
    STD(.handles = fat_std_handles,   \
        .open = fat_std_open,         \
        .close = fat_std_close,       \
        .read = fat_std_read,         \
        .write = fat_std_write,       \
        .sync = fat_std_sync,         \
        .lseek = fat_std_lseek,       \
        .file = true,                 \
        .drive = &fat_drive))

#endif /* _OSAL_FAT_FAT_H_ */
