/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The filesystem, osal/fs.h and osal/dir.h, which the MiSTer has none of
 * yet: FS: is an empty drive with its root as the working directory. Every
 * open fails with ENOENT and every directory call with ENOSYS, so no
 * descriptor is ever handed out to be used. */

#include "osal/dir.h"
#include "osal/fs.h"

#include <string.h>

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

int fs_rom_open(const char *path, uint8_t flags, api_errno *err)
{
    (void)path, (void)flags;
    fs_enoent(err);
    return -1;
}

bool fs_rom_remove(const char *name, api_errno *err)
{
    (void)name;
    return fs_enoent(err);
}

std_rw_result fs_std_close(int desc, api_errno *err)
{
    (void)desc;
    return fs_ebadf(err);
}

std_rw_result fs_std_read(int desc, char *buf, uint32_t count, uint32_t *got,
                          api_errno *err)
{
    (void)desc, (void)buf, (void)count, (void)got;
    return fs_ebadf(err);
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
    (void)desc, (void)whence, (void)off, (void)pos;
    fs_ebadf(err);
    return -1;
}

/* No program runs without a filesystem to load it from, so no path is
 * ever held. */
char *os_dir_path_hold(const char *path)
{
    (void)path;
    return NULL;
}

void os_dir_path_drop(char *path)
{
    (void)path;
}

static const char fs_cwd[] = "FS:/";

bool drive_getcwd(char *buf, size_t size, api_errno *err)
{
    if (size < sizeof fs_cwd)
    {
        *err = API_ERANGE;
        return false;
    }
    memcpy(buf, fs_cwd, sizeof fs_cwd);
    return true;
}

bool drive_stat(const char *path, f_stat_t *info, api_errno *err)
{
    (void)path, (void)info;
    return fs_enosys(err);
}

bool drive_unlink(const char *path, api_errno *err)
{
    (void)path;
    return fs_enosys(err);
}

bool drive_rename(const char *oldname, const char *newname, api_errno *err)
{
    (void)oldname, (void)newname;
    return fs_enosys(err);
}

bool drive_mkdir(const char *path, api_errno *err)
{
    (void)path;
    return fs_enosys(err);
}

bool drive_chdir(const char *path, api_errno *err)
{
    (void)path;
    return fs_enosys(err);
}

bool drive_chmod(const char *path, uint8_t attr, uint8_t mask, api_errno *err)
{
    (void)path, (void)attr, (void)mask;
    return fs_enosys(err);
}

bool drive_utime(const char *path, const f_stat_t *info, api_errno *err)
{
    (void)path, (void)info;
    return fs_enosys(err);
}

std_rw_result drive_getfree(const char *path, uint32_t *tot_sect,
                            uint32_t *fre_sect, api_errno *err)
{
    (void)path, (void)tot_sect, (void)fre_sect;
    *err = API_ENOSYS;
    return STD_ERROR;
}

bool drive_getlabel(const char *path, char *label, size_t size, api_errno *err)
{
    (void)path, (void)label, (void)size;
    return fs_enosys(err);
}

bool drive_setlabel(const char *path, api_errno *err)
{
    (void)path;
    return fs_enosys(err);
}

bool drive_opendir(const char *path, int *des, api_errno *err)
{
    (void)path, (void)des;
    return fs_enosys(err);
}

bool drive_readdir(int des, f_stat_t *info, api_errno *err)
{
    (void)des, (void)info;
    return fs_enosys(err);
}

bool drive_closedir(int des, api_errno *err)
{
    (void)des;
    return fs_enosys(err);
}

bool drive_rewinddir(int des, api_errno *err)
{
    (void)des;
    return fs_enosys(err);
}

bool drive_validate(int des, api_errno *err)
{
    (void)des;
    return fs_enosys(err);
}

bool drive_dir_path(int des, char *buf, size_t size)
{
    (void)des, (void)buf, (void)size;
    return false;
}

bool drive_reopendir(int des, const char *path, api_errno *err)
{
    (void)des, (void)path;
    return fs_enosys(err);
}
