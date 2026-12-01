/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The MiSTer's only drive is SAVE:, a FatFs volume in the ROM's .sav
 * (osal/fat/save.h), whose backing, sw/sav.c, is hps_io's SD slot 0. What
 * is left here is the ROM in the slot, host/fpga/sw/stage.h's descriptor,
 * which the start opens through fs_rom_adopt and the only one this unit's
 * STD calls take. It is the null drive's one ROM (core/rom/nodrive.h),
 * whose ":name" fs_rom_open opens it by for core/rom/asset.c, whose
 * savestate load reopens the running ROM by name. */

#include "fs.h"
#include "bridge.h"
#include "host/fpga/sw/stage.h"

#include "core/rom/nodrive.h"
#include "host/host.h"
#include "osal/fs.h"

#include <string.h>

int fs_rom_adopt(api_errno *err)
{
    if (!ROM_LOADED)
    {
        *err = API_ENOENT;
        return -1;
    }
    return stage_rom_adopt(ROM_SIZE, err);
}

/* Main names the .sav itself, saves/RP6502/<file>.sav, and mounts it on
 * the slot, so no host path reaches it: save.c's name for it, the ROM's
 * FS_ROM_FILE made .sav by fs_host_path below, is only what sw/sav.c is
 * handed and never looks at. */
const char *host_save_file(void)
{
    return NULL;
}

/* A program names no host path, so only the ROM's ":name" has one. */
bool fs_host_path(const char *path, char *buf, size_t size)
{
    const char *host = path[0] == ':' ? nodrive_file(path) : NULL;
    size_t len = host ? strlen(host) : size;
    if (len >= size)
        return false;
    memcpy(buf, host, len + 1);
    return true;
}

/* Only the loader opens a ROM, for reading, by the ":name" of the one in
 * the slot. No drive holds one. */
int fs_rom_open(const char *path, uint8_t flags, api_errno *err)
{
    if (flags != FS_RD)
    {
        *err = API_EINVAL;
        return -1;
    }
    if (path[0] == ':')
        return nodrive_open(path, err);
    *err = API_ENOENT;
    return -1;
}

/* The slot is the one file the MiSTer has, whatever it is named. */
int fs_rom_open_host(const char *host, api_errno *err)
{
    (void)host;
    return fs_rom_adopt(err);
}

/* The ROM's descriptor is the only one here; FatFs hands out the files. */
std_rw_result fs_std_close(int desc, api_errno *err)
{
    if (stage_rom_desc(desc))
        return stage_rom_close();
    *err = API_EBADF;
    return STD_ERROR;
}

std_rw_result fs_std_read(int desc, char *buf, uint32_t count, uint32_t *got,
                          api_errno *err)
{
    *got = 0;
    if (stage_rom_desc(desc))
        return stage_rom_read(buf, count, got);
    *err = API_EBADF;
    return STD_ERROR;
}

int fs_std_lseek(int desc, int8_t whence, int32_t off, int32_t *pos,
                 api_errno *err)
{
    if (stage_rom_desc(desc))
        return stage_rom_lseek(whence, off, pos, err);
    *err = API_EBADF;
    return -1;
}
