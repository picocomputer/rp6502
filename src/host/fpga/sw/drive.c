/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* FS:'s directory calls, osal/dir.h, on an FPGA host whose filesystem has
 * none, the MiSTer until its SAVE: is a volume: the working directory is fixed at the host's FPGA_FS_CWD, and every
 * other call is ENOSYS. A chdir to where it already is succeeds, which a
 * savestate's load of the working directory makes. */

#include "fpga_host.h"

#include "core/api/dir.h"
#include "core/sys/sst.h"
#include "osal/dir.h"
#include "osal/fs.h"

#include <string.h>

#define DRIVE_SST(X) X(SKIP, fs_drive, "fixed at build")
SST_TABLE(drive, DRIVE_SST)

static const char drive_cwd[] = FPGA_FS_CWD;

static bool drive_getcwd(char *buf, size_t size, api_errno *err)
{
    if (size < sizeof drive_cwd)
    {
        *err = API_ERANGE;
        return false;
    }
    memcpy(buf, drive_cwd, sizeof drive_cwd);
    return true;
}

static bool drive_enosys(api_errno *err)
{
    *err = API_ENOSYS;
    return false;
}

static bool drive_stat(const char *path, f_stat_t *info, api_errno *err)
{
    (void)path, (void)info;
    return drive_enosys(err);
}

static bool drive_unlink(const char *path, api_errno *err)
{
    (void)path;
    return drive_enosys(err);
}

static bool drive_rename(const char *oldname, const char *newname, api_errno *err)
{
    (void)oldname, (void)newname;
    return drive_enosys(err);
}

static bool drive_mkdir(const char *path, api_errno *err)
{
    (void)path;
    return drive_enosys(err);
}

static bool drive_chdir(const char *path, api_errno *err)
{
    if (!strcmp(path, drive_cwd))
        return true;
    return drive_enosys(err);
}

static bool drive_chmod(const char *path, uint8_t attr, uint8_t mask, api_errno *err)
{
    (void)path, (void)attr, (void)mask;
    return drive_enosys(err);
}

static bool drive_utime(const char *path, const f_stat_t *info, api_errno *err)
{
    (void)path, (void)info;
    return drive_enosys(err);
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
    return drive_enosys(err);
}

static bool drive_setlabel(const char *path, api_errno *err)
{
    (void)path;
    return drive_enosys(err);
}

static bool drive_opendir(int des, const char *path, api_errno *err)
{
    (void)des, (void)path;
    return drive_enosys(err);
}

static bool drive_readdir(int des, f_stat_t *info, api_errno *err)
{
    (void)des, (void)info;
    return drive_enosys(err);
}

static bool drive_closedir(int des, api_errno *err)
{
    (void)des;
    return drive_enosys(err);
}

static bool drive_rewinddir(int des, api_errno *err)
{
    (void)des;
    return drive_enosys(err);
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
