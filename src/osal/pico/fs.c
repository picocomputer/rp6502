/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "osal/fat/fat.h"
#include "osal/pico/errmap.h"
#include "osal/pico/fs.h"
#include "core/str/path.h"
#include "fatfs/ff.h"
#include "osal/pico/lfs.h"
#include "machine.h"
#include <assert.h>
#include <stdio.h> /* SEEK_SET/CUR/END */
#include <string.h>

// A program's files are osal/fat's. Beside them are two descriptors that only
// fs_rom_open returns, which fat_std_open never counts as high as. The ROM
// read descriptor is littlefs when the path begins with ':' -- the null
// drive, where installed ROMs live beside the system's own files -- and the
// FatFs ROM file otherwise. The ROM write descriptor is always littlefs.
static_assert(FAT_ROM_FIL == 1);
#define FS_DESC_ROM FAT_DESC_ROM
#define FS_DESC_ROM_WR (FAT_DESC_ROM + 1)
static bool rom_rd_lfs_live;
static lfs_file_t rom_rd_lfs;
LFS_FILE_CONFIG(rom_rd_lfs_cfg, static);
static bool rom_wr_live;
static lfs_file_t rom_wr_lfs;
LFS_FILE_CONFIG(rom_wr_lfs_cfg, static);

int HOST_IN_FLASH_FUNC fs_rom_open(const char *path, uint8_t flags, api_errno *err)
{
    if (flags == (FS_WR | FS_CREAT | FS_EXCL))
    {
        if (path[0] != ':')
        {
            *err = API_EINVAL;
            return -1;
        }
        assert(!rom_wr_live);
        int lfsresult = lfs_file_opencfg(&lfs_volume, &rom_wr_lfs, path + 1,
                                         LFS_O_WRONLY | LFS_O_CREAT | LFS_O_EXCL,
                                         &rom_wr_lfs_cfg);
        if (lfsresult < 0)
        {
            // littlefs reports a full volume on create as a name too long.
            *err = lfsresult == LFS_ERR_NAMETOOLONG ? API_ENOSPC
                                                    : lfs_error_to_api(lfsresult);
            return -1;
        }
        rom_wr_live = true;
        return FS_DESC_ROM_WR;
    }
    if (flags != FS_RD)
    {
        *err = API_EINVAL;
        return -1;
    }
    assert(!rom_rd_lfs_live);
    if (path[0] != ':')
        return fat_rom_open(path, err);
    int lfsresult = lfs_file_opencfg(&lfs_volume, &rom_rd_lfs, path + 1,
                                     LFS_O_RDONLY, &rom_rd_lfs_cfg);
    if (lfsresult < 0)
    {
        *err = lfs_error_to_api(lfsresult);
        return -1;
    }
    rom_rd_lfs_live = true;
    return FS_DESC_ROM;
}

bool HOST_IN_FLASH_FUNC fs_rom_remove(const char *name, api_errno *err)
{
    if (name[0] == ':')
        name++;
    int lfsresult = lfs_remove(&lfs_volume, name);
    if (lfsresult < 0)
    {
        *err = lfs_error_to_api(lfsresult);
        return false;
    }
    return true;
}

static bool rom_lfs_file(int desc, lfs_file_t **file)
{
    if (desc == FS_DESC_ROM && rom_rd_lfs_live)
    {
        *file = &rom_rd_lfs;
        return true;
    }
    if (desc == FS_DESC_ROM_WR && rom_wr_live)
    {
        *file = &rom_wr_lfs;
        return true;
    }
    return false;
}

/* A path with a drive and a separator after it is absolute already. Any
 * other is in the working directory of its drive, or of the current one: a
 * separator after the drive, or at the start, puts it at that drive's
 * root. A ":NAME" is an installed ROM, in littlefs, which no path of a
 * drive names. */
bool HOST_IN_FLASH_FUNC fs_host_path(const char *path, char *buf, size_t size)
{
    if (path[0] == ':')
        return false;
    const char *colon = strchr(path, ':');
    const char *rest = colon ? colon + 1 : path;
    size_t len = colon ? (size_t)(rest - path) : 0;
    if (len >= size)
        return false;
    memcpy(buf, path, len);
    buf[len] = 0;
    if (!colon || !path_is_sep(*rest))
    {
        /* f_getcwd gives the folder of the drive named in buf, or of the
         * current drive when buf is empty (an RP6502 change to FatFs). */
        if (f_getcwd(buf, size) != FR_OK)
            return false;
        char *drive_end = strchr(buf, ':');
        if (!drive_end)
            return false;
        len = path_is_sep(*rest) ? (size_t)(drive_end + 1 - buf) : strlen(buf);
    }
    while (path_is_sep(*rest))
        rest++;
    bool sep = !len || buf[len - 1] != '/';
    if (len + sep + strlen(rest) >= size)
        return false;
    if (sep)
        buf[len++] = '/';
    strcpy(buf + len, rest);
    return true;
}

void fs_std_settle(void)
{
}

/* The fs_std_ calls are for the descriptors of fs_rom_open: the loader and
 * ROM: (core/rom) read a ROM through them, and an install writes one. A
 * program's files are osal/fat's own rows'. */
std_rw_result fs_std_close(int desc, api_errno *err)
{
    lfs_file_t *lf;
    if (!rom_lfs_file(desc, &lf))
        return fat_std_close(desc, err);
    int lfsresult = lfs_file_close(&lfs_volume, lf);
    if (desc == FS_DESC_ROM)
        rom_rd_lfs_live = false;
    else
        rom_wr_live = false;
    if (lfsresult < 0)
    {
        *err = lfs_error_to_api(lfsresult);
        return STD_ERROR;
    }
    return STD_OK;
}

std_rw_result fs_std_read(int desc, char *buf, uint32_t count, uint32_t *bytes_read, api_errno *err)
{
    lfs_file_t *lf;
    if (!rom_lfs_file(desc, &lf))
        return fat_std_read(desc, buf, count, bytes_read, err);
    lfs_ssize_t lfsresult = lfs_file_read(&lfs_volume, lf, buf, count);
    if (lfsresult < 0)
    {
        *bytes_read = 0;
        *err = lfs_error_to_api((int)lfsresult);
        return STD_ERROR;
    }
    *bytes_read = (uint32_t)lfsresult;
    return STD_OK;
}

std_rw_result fs_std_write(int desc, const char *buf, uint32_t count, uint32_t *bytes_written, api_errno *err)
{
    lfs_file_t *lf;
    if (!rom_lfs_file(desc, &lf))
        return fat_std_write(desc, buf, count, bytes_written, err);
    lfs_ssize_t lfsresult = lfs_file_write(&lfs_volume, lf, buf, count);
    if (lfsresult < 0)
    {
        *bytes_written = 0;
        *err = lfs_error_to_api((int)lfsresult);
        return STD_ERROR;
    }
    *bytes_written = (uint32_t)lfsresult;
    return STD_OK;
}

int fs_std_lseek(int desc, int8_t whence, int32_t offset, int32_t *pos, api_errno *err)
{
    lfs_file_t *lf;
    if (!rom_lfs_file(desc, &lf))
        return fat_std_lseek(desc, whence, offset, pos, err);
    int lfs_whence = whence == SEEK_SET   ? LFS_SEEK_SET
                     : whence == SEEK_CUR ? LFS_SEEK_CUR
                     : whence == SEEK_END ? LFS_SEEK_END
                                          : -1;
    if (lfs_whence < 0)
    {
        *err = API_EINVAL;
        return -1;
    }
    /* littlefs refuses a position past LFS_FILE_MAX, 0x7FFFFFFF, so what
     * it returns always fits *pos; fat_std_lseek has to check. */
    lfs_soff_t lfsresult = lfs_file_seek(&lfs_volume, lf, offset, lfs_whence);
    if (lfsresult < 0)
    {
        *err = lfs_error_to_api((int)lfsresult);
        return -1;
    }
    *pos = (int32_t)lfsresult;
    return 0;
}
