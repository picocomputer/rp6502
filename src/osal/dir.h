/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _OSAL_DIR_H_
#define _OSAL_DIR_H_

#include "core/api/api.h"
#include "core/api/std.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define DIR_MAX_OPEN 8

#define F_NAME_MAX 255   /* fname, the long name */
#define F_ALTNAME_MAX 12 /* altname, the 8.3 short name where there is one */

typedef struct
{
    uint32_t fsize;
    uint16_t fdate; /* DOS date: (year-1980)<<9 | month<<5 | day */
    uint16_t ftime; /* DOS time: hour<<11 | minute<<5 | second/2 */
    uint16_t crdate;
    uint16_t crtime;
    uint8_t fattrib; /* RDO 0x01 HID 0x02 SYS 0x04 DIR 0x10 ARC 0x20 */
    char altname[F_ALTNAME_MAX + 1];
    char fname[F_NAME_MAX + 1];
} f_stat_t;

/* The one entry that stat returns for a drive root on every machine: a
 * directory named "/" with no size and no dates. */
static inline void f_stat_root(f_stat_t *info)
{
    memset(info, 0, sizeof *info);
    info->fattrib = 0x10;
    info->fname[0] = '/';
}

/* The calls of one drive, which a row of the STD table names with .drive
 * (core/api/std.h). core/api/dir.c routes each path to its row, an
 * unqualified one to the current drive, and calls through here. A path
 * arrives as the program wrote it, with any drive name still on it.
 *
 * A directory descriptor is core/api/dir.c's: opendir is given the free slot
 * des, and each drive keeps its open directories in its own pool, indexed by
 * that slot. readdir, closedir, rewinddir and dir_path are only called with a
 * slot that this drive opened. */
typedef struct drive_ops
{
    bool (*stat)(const char *path, f_stat_t *info, api_errno *err);
    bool (*unlink)(const char *path, api_errno *err);
    bool (*rename)(const char *oldname, const char *newname, api_errno *err);
    bool (*mkdir)(const char *path, api_errno *err);
    bool (*chdir)(const char *path, api_errno *err);
    bool (*chmod)(const char *path, uint8_t attr, uint8_t mask, api_errno *err);
    bool (*utime)(const char *path, const f_stat_t *info, api_errno *err);
    /* Counts in 512 byte sectors. STD_PENDING means the counts are not ready
     * yet, and core/api/dir.c dispatches the op again with the same path, so
     * a call made while a query is in flight polls that query rather than
     * starting another. */
    std_rw_result (*getfree)(const char *path, uint32_t *tot_sect, uint32_t *fre_sect,
                             api_errno *err);
    bool (*getcwd)(char *buf, size_t size, api_errno *err);
    bool (*getlabel)(const char *path, char *label, size_t size, api_errno *err);
    bool (*setlabel)(const char *path, api_errno *err);
    /* opendir also reopens a slot for a savestate load. It does not restore
     * the read position; core/api/dir.c winds the entry count it kept. */
    bool (*opendir)(int des, const char *path, api_errno *err);
    bool (*readdir)(int des, f_stat_t *info, api_errno *err);
    bool (*closedir)(int des, api_errno *err);
    bool (*rewinddir)(int des, api_errno *err);
    /* An absolute path, because a savestate load restores the working
     * directory separately and the guest may have moved it since. */
    bool (*dir_path)(int des, char *buf, size_t size);
    /* The drive is the same on every machine, as SAVE: is. A drive that is
     * not is the host's own, and its working directory is the host
     * process's. */
    bool portable;
} drive_ops_t;

void oem_fs_code_page(uint16_t cp);

char *os_dir_realpath(const char *path);

/* A copy of a path that stays valid until os_dir_path_drop. A board with no
 * heap answers from static buffers and returns NULL for a path that will not
 * fit one. */
char *os_dir_path_hold(const char *path);
void os_dir_path_drop(char *path);

#endif /* _OSAL_DIR_H_ */
