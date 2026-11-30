/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The filesystem's files, osal/fs.h, which the MiSTer has none of yet: FS:
 * is an empty drive, whose directory calls are host/fpga/sw/drive.c's, and
 * every open on it of a name FAT could hold fails with ENOENT. SAVE: has no volume behind it yet,
 * so every open there fails with ENODEV, as on a drive the machine lacks.
 * The one descriptor is the ROM in the slot, host/fpga/sw/stage.h's, which
 * the start opens through fs_rom_adopt. It is the null drive's one ROM
 * (core/rom/nodrive.h), whose ":name" fs_rom_open opens it by for
 * core/rom/asset.c, whose savestate load reopens the running ROM by
 * name. */

#include "fs.h"
#include "bridge.h"
#include "host/fpga/sw/stage.h"
#include "osal/fs.h"
#include "core/api/save.h"
#include "core/rom/nodrive.h"
#include "core/str/path.h"
#include "osal/dir.h"

#include <string.h>
#include <strings.h>

static bool fs_enoent(api_errno *err)
{
    *err = API_ENOENT;
    return false;
}

static std_rw_result fs_ebadf(api_errno *err)
{
    *err = API_EBADF;
    return STD_ERROR;
}

bool fs_std_handles(const char *path)
{
    (void)path;
    return true;
}

/* The name after an FS: drive, or path when it has none. */
static const char *fs_strip_drive(const char *path)
{
    if (!strncasecmp(path, "FS:", 3))
        return path + 3;
    return path;
}

/* A name with another drive is ENODEV and one FAT cannot hold EINVAL, as
 * on every drive; any other is not there. */
int fs_std_open(const char *path, uint8_t flags, api_errno *err)
{
    (void)flags;
    const char *rest = fs_strip_drive(path);
    if (path_fat_ok(rest, rest != path, err))
        fs_enoent(err);
    return -1;
}

int fs_save_open(const char *name, uint8_t flags, api_errno *err)
{
    (void)name, (void)flags;
    *err = API_ENODEV;
    return -1;
}

int fs_rom_adopt(api_errno *err)
{
    return stage_rom_adopt(ROM_SIZE, err);
}

/* The ROM in the slot by its ":name", for reading only. FS: holds none. */
int fs_rom_open(const char *path, uint8_t flags, api_errno *err)
{
    if (flags != FS_RD)
    {
        *err = API_EINVAL;
        return -1;
    }
    if (path[0] == ':')
        return nodrive_open(path, err);
    fs_enoent(err);
    return -1;
}

/* FatFs is the only one that takes the code page, and the MiSTer has none
 * of it yet. */
void oem_fs_code_page(uint16_t cp)
{
    (void)cp;
}

/* The slot is the one file the MiSTer has, whatever it is named. */
int fs_rom_open_host(const char *host, api_errno *err)
{
    (void)host;
    return fs_rom_adopt(err);
}

std_rw_result fs_std_close(int desc, api_errno *err)
{
    if (!stage_rom_desc(desc))
        return fs_ebadf(err);
    return stage_rom_close();
}

std_rw_result fs_std_read(int desc, char *buf, uint32_t count, uint32_t *got,
                          api_errno *err)
{
    *got = 0;
    if (!stage_rom_desc(desc))
        return fs_ebadf(err);
    return stage_rom_read(buf, count, got);
}

std_rw_result fs_std_write(int desc, const char *buf, uint32_t count,
                           uint32_t *put, api_errno *err)
{
    (void)desc, (void)buf, (void)count, (void)put;
    return fs_ebadf(err);
}

std_rw_result fs_std_sync(int desc, api_errno *err)
{
    (void)desc;
    return fs_ebadf(err);
}

int fs_std_lseek(int desc, int8_t whence, int32_t off, int32_t *pos,
                 api_errno *err)
{
    if (!stage_rom_desc(desc))
    {
        fs_ebadf(err);
        return -1;
    }
    return stage_rom_lseek(whence, off, pos, err);
}
