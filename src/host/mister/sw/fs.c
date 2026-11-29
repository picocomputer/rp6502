/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The filesystem, osal/fs.h and osal/dir.h, which the MiSTer has none of
 * yet: FS: is an empty drive with its root as the working directory. Every
 * open fails with ENOENT and every directory call with ENOSYS. The one
 * descriptor is the ROM in the slot, host/fpga/sw/stage.h's, which the
 * start and an exec of FS_ROM_NAME open. */

#include "fs.h"
#include "bridge.h"
#include "host/fpga/sw/stage.h"
#include "osal/dir.h"
#include "osal/fs.h"

#include <string.h>
#include <strings.h>

/* The ROM's descriptor, the only one. */
#define FS_DESC_ROM 0

static bool fs_enoent(api_errno *err)
{
    *err = API_ENOENT;
    return false;
}

static bool fs_enosys(api_errno *err)
{
    *err = API_ENOSYS;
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

int fs_std_open(const char *path, uint8_t flags, api_errno *err)
{
    (void)path, (void)flags;
    fs_enoent(err);
    return -1;
}

int fs_save_open(const char *name, uint8_t flags, api_errno *err)
{
    (void)name, (void)flags;
    fs_enoent(err);
    return -1;
}

void fs_save_start(void)
{
}

int fs_rom_adopt(api_errno *err)
{
    uint32_t len = ROM_SIZE;
    if (!len || len > ROM_MAX)
    {
        *err = len ? API_ENOMEM : API_ENOENT;
        return -1;
    }
    stage_rom_open(len);
    return FS_DESC_ROM;
}

int fs_rom_open(const char *path, uint8_t flags, api_errno *err)
{
    if (flags != FS_RD)
    {
        *err = API_EACCES;
        return -1;
    }
    if (strcasecmp(path, FS_ROM_NAME))
    {
        fs_enoent(err);
        return -1;
    }
    return fs_rom_adopt(err);
}

bool fs_rom_remove(const char *name, api_errno *err)
{
    (void)name;
    return fs_enoent(err);
}

std_rw_result fs_std_close(int desc, api_errno *err)
{
    if (desc != FS_DESC_ROM || !stage_rom_used())
        return fs_ebadf(err);
    stage_rom_close();
    return STD_OK;
}

std_rw_result fs_std_read(int desc, char *buf, uint32_t count, uint32_t *got,
                          api_errno *err)
{
    *got = 0;
    if (desc != FS_DESC_ROM || !stage_rom_used())
        return fs_ebadf(err);
    *got = stage_rom_read(buf, count);
    return STD_OK;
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
    if (desc != FS_DESC_ROM || !stage_rom_used())
    {
        fs_ebadf(err);
        return -1;
    }
    if (!stage_rom_lseek(whence, off, pos))
    {
        *err = API_EINVAL;
        return -1;
    }
    return 0;
}

/* The one program that can run is the ROM in the slot, so the one path
 * worth holding is FS_ROM_NAME, which is held as it is, with nothing
 * copied. Any other path is never run, so it is not held. */
char *os_dir_path_hold(const char *path)
{
    return strcasecmp(path, FS_ROM_NAME) ? NULL : (char *)FS_ROM_NAME;
}

void os_dir_path_drop(char *path)
{
    (void)path;
}

static const char fs_cwd[] = "FS:/";

static bool drive_getcwd(char *buf, size_t size, api_errno *err)
{
    if (size < sizeof fs_cwd)
    {
        *err = API_ERANGE;
        return false;
    }
    memcpy(buf, fs_cwd, sizeof fs_cwd);
    return true;
}

static bool drive_stat(const char *path, f_stat_t *info, api_errno *err)
{
    (void)path, (void)info;
    return fs_enosys(err);
}

static bool drive_unlink(const char *path, api_errno *err)
{
    (void)path;
    return fs_enosys(err);
}

static bool drive_rename(const char *oldname, const char *newname, api_errno *err)
{
    (void)oldname, (void)newname;
    return fs_enosys(err);
}

static bool drive_mkdir(const char *path, api_errno *err)
{
    (void)path;
    return fs_enosys(err);
}

static bool drive_chdir(const char *path, api_errno *err)
{
    (void)path;
    return fs_enosys(err);
}

static bool drive_chmod(const char *path, uint8_t attr, uint8_t mask, api_errno *err)
{
    (void)path, (void)attr, (void)mask;
    return fs_enosys(err);
}

static bool drive_utime(const char *path, const f_stat_t *info, api_errno *err)
{
    (void)path, (void)info;
    return fs_enosys(err);
}

static std_rw_result drive_getfree(const char *path, uint32_t *tot_sect,
                                   uint32_t *fre_sect, api_errno *err)
{
    (void)path, (void)tot_sect, (void)fre_sect;
    *err = API_ENOSYS;
    return STD_ERROR;
}

static bool drive_getlabel(const char *path, char *label, size_t size, api_errno *err)
{
    (void)path, (void)label, (void)size;
    return fs_enosys(err);
}

static bool drive_setlabel(const char *path, api_errno *err)
{
    (void)path;
    return fs_enosys(err);
}

static bool drive_opendir(int des, const char *path, api_errno *err)
{
    (void)des, (void)path;
    return fs_enosys(err);
}

static bool drive_readdir(int des, f_stat_t *info, api_errno *err)
{
    (void)des, (void)info;
    return fs_enosys(err);
}

static bool drive_closedir(int des, api_errno *err)
{
    (void)des;
    return fs_enosys(err);
}

static bool drive_rewinddir(int des, api_errno *err)
{
    (void)des;
    return fs_enosys(err);
}

static bool drive_dir_path(int des, char *buf, size_t size)
{
    (void)des, (void)buf, (void)size;
    return false;
}

const drive_ops_t fs_drive = {
    .stat = drive_stat,
    .unlink = drive_unlink,
    .rename = drive_rename,
    .mkdir = drive_mkdir,
    .chdir = drive_chdir,
    .chmod = drive_chmod,
    .utime = drive_utime,
    .getfree = drive_getfree,
    .getcwd = drive_getcwd,
    .getlabel = drive_getlabel,
    .setlabel = drive_setlabel,
    .opendir = drive_opendir,
    .readdir = drive_readdir,
    .closedir = drive_closedir,
    .rewinddir = drive_rewinddir,
    .dir_path = drive_dir_path,
};
