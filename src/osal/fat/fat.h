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
#include "osal/dir.h"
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

/* A machine whose SAVE: is backed by a file on another FatFs volume, the
 * Pico, sets FAT_SAV_FIL 1 in its machine.h, for the lock FatFs takes on
 * that file. */
#ifndef FAT_SAV_FIL
#define FAT_SAV_FIL 0
#endif

/* On a machine that makes savestates, whose machine.h defines RP6502_SST,
 * each open file and directory keeps its absolute path on the heap, for
 * fat_std_ident and the drive's dir_path, because FatFs cannot name what an
 * object has open. */

/* The files a program can have open on FatFs, and the descriptor of the ROM
 * file. */
#define FAT_FIL_MAX 8
#define FAT_DESC_ROM FAT_FIL_MAX

/* The FatFs volumes of a machine's own, as one drive row, whose
 * directory calls are these. SAVE: is a row of its own (osal/fat/save.h),
 * which calls these with every path naming SAVE:. fat_getcwd is
 * fat_drive_getcwd for buf already holding a drive name, whose folder it
 * gives, or nothing, for the current volume's (an RP6502 change to
 * f_getcwd). */
extern const struct drive_ops fat_drive;
bool fat_drive_stat(const char *path, f_stat_t *info, api_errno *err);
bool fat_drive_unlink(const char *path, api_errno *err);
bool fat_drive_rename(const char *oldname, const char *newname, api_errno *err);
bool fat_drive_mkdir(const char *path, api_errno *err);
bool fat_drive_chdir(const char *path, api_errno *err);
bool fat_drive_chmod(const char *path, uint8_t attr, uint8_t mask, api_errno *err);
bool fat_drive_utime(const char *path, const f_stat_t *info, api_errno *err);
std_rw_result fat_drive_getfree(const char *path, uint32_t *tot_sect, uint32_t *fre_sect,
                                api_errno *err);
bool fat_drive_getcwd(char *buf, size_t size, api_errno *err);
bool fat_getcwd(char *buf, size_t size, api_errno *err);
bool fat_drive_getlabel(const char *path, char *label, size_t size, api_errno *err);
bool fat_drive_setlabel(const char *path, api_errno *err);
bool fat_drive_opendir(int des, const char *path, api_errno *err);
bool fat_drive_readdir(int des, f_stat_t *info, api_errno *err);
bool fat_drive_closedir(int des, api_errno *err);
bool fat_drive_rewinddir(int des, api_errno *err);
bool fat_drive_dir_path(int des, char *buf, size_t size);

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

#ifdef RP6502_SST
/* A descriptor in core/api/std.h's savestate shape: its absolute path and its
 * position. The reopen opens the path again, which names its volume. */
bool fat_std_ident(int desc, sst_cursor_t *c);
int fat_std_reopen(sst_cursor_t *c, uint8_t mode, api_errno *err);

/* The absolute form of path, which starts with its volume's name, as a heap
 * copy, or NULL when it does not fit a path. */
char *fat_abs_path(const char *path);
#endif

/* Every file and directory open on fs closed, their data written, before fs
 * is unmounted. A descriptor of one is then not open: a later call on it
 * fails with EBADF. fat_release_files is the files' half. */
void fat_release(const FATFS *fs);
void fat_release_files(const FATFS *fs);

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
        .file = true)                 \
    DRIVE(fat_drive))

#endif /* _OSAL_FAT_FAT_H_ */
