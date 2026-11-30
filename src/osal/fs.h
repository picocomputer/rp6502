/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _OSAL_FS_H_
#define _OSAL_FS_H_

#include "core/api/std.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FS_RD 0x01
#define FS_WR 0x02
#define FS_CREAT 0x10
#define FS_TRUNC 0x20
#define FS_APPEND 0x40
#define FS_EXCL 0x80

/* The host's own drive, osal/dir.h's calls of it. fs_std_handles claims its
 * drive names, as core/api/std.h asks of a drive row. */
extern const struct drive_ops fs_drive;
bool fs_std_handles(const char *path);
int fs_std_open(const char *path, uint8_t flags, api_errno *err);
std_rw_result fs_std_close(int desc, api_errno *err);
std_rw_result fs_std_read(int desc, char *buf, uint32_t count, uint32_t *got, api_errno *err);
std_rw_result fs_std_write(int desc, const char *buf, uint32_t count, uint32_t *put, api_errno *err);
std_rw_result fs_std_sync(int desc, api_errno *err);
int fs_std_lseek(int desc, int8_t whence, int32_t off, int32_t *pos, api_errno *err);

/* Leaves no transfer in flight, which a savestate needs because it reads and
 * writes the same memory a transfer is landing in. The host calls this before
 * it saves and before it loads. The transfer is cancelled and reaped rather
 * than allowed to finish, because finishing would advance the descriptor's
 * offset past bytes the 6502 never received, and the read that is dispatched
 * again after the load would start beyond them. A synchronous transport has
 * nothing in flight to cancel. */
void fs_std_settle(void);

/* Every transfer completes before the call returns, so a read lands on the
 * same scanline every run. A host with no window turns this on, because it has
 * no frame to keep smooth while it waits. A synchronous transport always
 * completes at once. */
void fs_std_immediate(bool on);

/* Save a descriptor and open it again, in core/api/std.h's shape. The name is
 * made absolute when the file is opened, because both the guest and this core
 * may chdir before the save. */
#define FS_PATH_SLOT (API_PATH_MAX + 1)
bool fs_std_ident(int desc, sst_cursor_t *c);
int fs_std_reopen(sst_cursor_t *c, uint8_t mode, api_errno *err);

/* A ROM image opened for reading, FS_RD, by a drive path or a ":name" on
 * the null drive, in the descriptor space of fs_std_. Other flags are
 * EINVAL, but for the Pico's install (osal/pico/fs.h). On the Pico a
 * ":name" is an installed ROM; on a machine that builds core/rom/nodrive.c
 * it is the one ROM the host started with from no drive. */
int fs_rom_open(const char *path, uint8_t flags, api_errno *err);

/* A host path, as opposed to a drive path, is in the host's syntax and in
 * UTF-8 whatever the code page, and the FAT name rules do not apply to it,
 * because a program never passes one. fs_host_realpath returns the absolute
 * form of a file or folder that exists, allocated for the caller to free,
 * or NULL. fs_rom_open_host opens the host's file of the ROM on no drive,
 * as nodrive_open asks, for reading as fs_rom_open does. */
char *fs_host_realpath(const char *host);
int fs_rom_open_host(const char *host, api_errno *err);

/* The absolute host path of path into buf of size bytes: a drive path on
 * the host's own drive, absolute or relative to its working directory, or
 * the ":name" of a ROM on no drive whose file the host has. False when the
 * host cannot name it or it does not fit. */
bool fs_host_path(const char *path, char *buf, size_t size);

#define FS_DRIVER DRIVER(            \
    STD(.handles = fs_std_handles,   \
        .open = fs_std_open,         \
        .close = fs_std_close,       \
        .read = fs_std_read,         \
        .write = fs_std_write,       \
        .sync = fs_std_sync,         \
        .lseek = fs_std_lseek,       \
        .file = true)                \
    DRIVE(fs_drive)                  \
    STD_SST(.ident = fs_std_ident,   \
            .reopen = fs_std_reopen, \
            .resumes_writes = false))

#endif /* _OSAL_FS_H_ */
