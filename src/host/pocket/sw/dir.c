/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "fs.h"
#include "core/sys/sst.h"

#include "core/api/dir.h"

#include <string.h>

static char paths[2][API_PATH_MAX + 1];

#define DIR_POCKET_SST(X)                                       \
    X(SKIP, paths, "held again by the paths a load puts back")   \
    X(SKIP, fs_drive, "fixed at build")
SST_TABLE(dir_pocket, DIR_POCKET_SST)

char *os_dir_path_hold(const char *path)
{
    size_t len = strlen(path);
    for (size_t i = 0; i < 2; i++)
        if (!paths[i][0] && len < sizeof paths[i])
        {
            memcpy(paths[i], path, len + 1);
            return paths[i];
        }
    return NULL;
}

void os_dir_path_drop(char *path)
{
    path[0] = '\0';
}

/* The working directory is fixed, at FS_SAVES_PATH, with the user's data. */
static const char drive_cwd[] = FS_DRIVE FS_SAVES_PATH;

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

/* A change to where it already is succeeds, which a savestate's load of
 * the working directory makes. */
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

static std_rw_result drive_getfree(const char *path, uint32_t *tot_sect, uint32_t *fre_sect, api_errno *err)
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
