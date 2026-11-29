/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "osal/fat/fat.h"
#include "core/api/api.h"
#include "core/str/path.h"
#include "osal/dir.h"
#include "fatfs/ff.h"
#include "machine.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static_assert(FF_LFN_BUF == 255);
static_assert(FF_SFN_BUF == 12);
static_assert(FF_USE_CHMOD == 1);
static_assert(FF_FS_CRTIME == 1);
static_assert(FF_USE_LABEL == 1);
static_assert(FF_LFN_UNICODE == 0);

static_assert(FF_LFN_BUF == F_NAME_MAX);
static_assert(FF_SFN_BUF == F_ALTNAME_MAX);

/* Indexed by core/api/dir.c's descriptor. */
static DIR dirs[DIR_MAX_OPEN];

#ifdef RP6502_SST
/* The absolute path each directory was opened by, or NULL. */
static char *dir_paths[DIR_MAX_OPEN];
#define FAT_DIR_PATHS_SST(X) X(SKIP, dir_paths, "the DIR row reopens each by the path kept here")
#else
#define FAT_DIR_PATHS_SST(X)
#endif

#define OSAL_FAT_DIR_SST(X)                                               \
    X(SKIP, dirs, "the DIR row reopens each by its path")                 \
    FAT_DIR_PATHS_SST(X)                                                  \
    X(SKIP, fat_drive, "fixed at build")                                  \
    X(SKIP, fat_save_drive, "fixed at build")
SST_TABLE(osal_fat_dir, OSAL_FAT_DIR_SST)

static void fat_forget_dir(int des)
{
#ifdef RP6502_SST
    free(dir_paths[des]);
    dir_paths[des] = NULL;
#else
    (void)des;
#endif
}

void fat_release(const FATFS *fs)
{
    fat_release_files(fs);
    for (int i = 0; i < DIR_MAX_OPEN; i++)
        if (dirs[i].obj.fs == fs)
        {
            f_closedir(&dirs[i]);
            dirs[i].obj.fs = NULL;
            fat_forget_dir(i);
        }
}

static inline bool fat_ok(FRESULT fresult, api_errno *err)
{
    if (fresult == FR_OK)
        return true;
    *err = fresult_to_api(fresult);
    return false;
}

/* The part of a path after its drive name, which ends at a ':' ahead of any
 * separator. */
static const char *HOST_IN_RAM_FUNC fat_after_drive(const char *path)
{
    const char *end = path + strcspn(path, ":/\\");
    return *end == ':' ? end + 1 : path;
}

bool HOST_IN_RAM_FUNC fat_path_ok(const char *path, api_errno *err)
{
    return path_fat_ok(fat_after_drive(path), true, err);
}

#ifdef RP6502_SST
/* f_getcwd names the current volume and its folder, and FatFs resolves the
 * "." and ".." that a path joined to it may hold. */
char *fat_abs_path(const char *path)
{
    char cwd[API_PATH_MAX + 1];
    if (f_getcwd(cwd, sizeof cwd) != FR_OK)
        return NULL;
    const char *rest = fat_after_drive(path);
    size_t drive = (size_t)(rest - path);
    const char *base = cwd;
    size_t base_len = strlen(cwd);
    if (path_is_sep(*rest))
    {
        /* Rooted: the volume the path names, or the current one. */
        if (drive)
            base = path, base_len = drive;
        else
            base_len = strcspn(cwd, ":") + 1;
    }
    else if (drive && f_getldnumber(path) != f_getldnumber(""))
        return NULL;
    bool sep = !path_is_sep(*rest) && *rest && !path_is_sep(cwd[base_len - 1]);
    size_t len = base_len + sep + strlen(rest);
    char *abs = len <= API_PATH_MAX ? malloc(len + 1) : NULL;
    if (!abs)
        return NULL;
    memcpy(abs, base, base_len);
    if (sep)
        abs[base_len] = '/';
    strcpy(abs + base_len + sep, rest);
    return abs;
}
#endif

bool fat_names_dir(const char *path)
{
    DIR dir;
    if (f_opendir(&dir, (const TCHAR *)path) != FR_OK)
        return false;
    f_closedir(&dir);
    return true;
}

static void stat_from_fatfs(f_stat_t *info, const FILINFO *fno)
{
    memcpy(info->fname, fno->fname, sizeof info->fname);
    memcpy(info->altname, fno->altname, sizeof info->altname);
    info->fsize = fno->fsize > 0xFFFFFFFF ? 0xFFFFFFFF : (uint32_t)fno->fsize;
    info->fattrib = fno->fattrib;
    info->fdate = fno->fdate;
    info->ftime = fno->ftime;
    info->crdate = fno->crdate;
    info->crtime = fno->crtime;
}

/* f_stat refuses a path that resolves to the root of a volume as an invalid
 * name, so the root entry is made here for such a path when it opens as a
 * directory. */
static bool drive_stat(const char *path, f_stat_t *info, api_errno *err)
{
    const char *rest = fat_after_drive(path);
    if (!path_fat_ok(rest, true, err))
        return false;
    if (!rest[0])
    {
        *err = f_getldnumber(path) < 0 ? API_ENODEV : API_EINVAL;
        return false;
    }
    FILINFO fno;
    FRESULT fresult = f_stat((const TCHAR *)path, &fno);
    if (fresult == FR_INVALID_NAME && fat_names_dir(path))
    {
        f_stat_root(info);
        return true;
    }
    if (!fat_ok(fresult, err))
        return false;
    stat_from_fatfs(info, &fno);
    return true;
}

static bool drive_opendir(int des, const char *path, api_errno *err)
{
    if (!fat_path_ok(path, err) ||
        !fat_ok(f_opendir(&dirs[des], (const TCHAR *)path), err))
        return false;
#ifdef RP6502_SST
    dir_paths[des] = fat_abs_path(path);
#endif
    return true;
}

static bool drive_readdir(int des, f_stat_t *info, api_errno *err)
{
    FILINFO fno;
    if (!fat_ok(f_readdir(&dirs[des], &fno), err))
        return false;
    stat_from_fatfs(info, &fno);
    return true;
}

static bool drive_closedir(int des, api_errno *err)
{
    fat_forget_dir(des);
    return fat_ok(f_closedir(&dirs[des]), err);
}

static bool drive_rewinddir(int des, api_errno *err)
{
    return fat_ok(f_rewinddir(&dirs[des]), err);
}

static bool drive_unlink(const char *path, api_errno *err)
{
    return fat_path_ok(path, err) && fat_ok(f_unlink((const TCHAR *)path), err);
}

/* RENAME follows rename(2). FatFs refuses a new name that exists, so an
 * entry of the same type there is removed first, which is not atomic. */
static bool drive_rename(const char *oldname, const char *newname, api_errno *err)
{
    if (!fat_path_ok(oldname, err) || !fat_path_ok(newname, err))
        return false;
    /* f_rename ignores the drive of the new name. */
    if (f_getldnumber(oldname) != f_getldnumber(newname))
    {
        *err = API_ENODEV;
        return false;
    }
    FRESULT fr = f_rename((const TCHAR *)oldname, (const TCHAR *)newname);
    /* f_rename refuses a move of a directory into itself before FR_EXIST. */
    if (fr == FR_EXIST)
    {
        if (fat_names_dir(oldname) != fat_names_dir(newname))
        {
            *err = API_EACCES;
            return false;
        }
        if ((fr = f_unlink((const TCHAR *)newname)) == FR_OK)
            fr = f_rename((const TCHAR *)oldname, (const TCHAR *)newname);
    }
    return fat_ok(fr, err);
}

static bool drive_mkdir(const char *path, api_errno *err)
{
    if (!fat_path_ok(path, err))
        return false;
    // f_mkdir refuses ".", "..", a root and a bare drive name as an invalid
    // name.
    FRESULT fresult = f_mkdir((const TCHAR *)path);
    if (fresult == FR_INVALID_NAME && fat_names_dir(path))
        fresult = FR_EXIST;
    return fat_ok(fresult, err);
}

/* f_chdir sets the folder of the drive it names without making that drive
 * current, so the drive is made current after it, as on the other
 * machines. */
static bool drive_chdir(const char *path, api_errno *err)
{
    if (!fat_path_ok(path, err) || !fat_ok(f_chdir((const TCHAR *)path), err))
        return false;
    if (strchr(path, ':'))
        f_chdrive((const TCHAR *)path);
    return true;
}

static bool drive_chmod(const char *path, uint8_t attr, uint8_t mask, api_errno *err)
{
    return fat_path_ok(path, err) &&
           fat_ok(f_chmod((const TCHAR *)path, attr, mask), err);
}

static bool drive_utime(const char *path, const f_stat_t *info, api_errno *err)
{
    /* f_utime reads only fdate, ftime, crdate and crtime out of a FILINFO. */
    FILINFO fno = {.fdate = info->fdate,
                   .ftime = info->ftime,
                   .crdate = info->crdate,
                   .crtime = info->crtime};
    return fat_path_ok(path, err) &&
           fat_ok(f_utime((const TCHAR *)path, &fno), err);
}

static bool drive_getcwd(char *buf, size_t size, api_errno *err)
{
    FRESULT fresult = f_getcwd((TCHAR *)buf, (UINT)size);
    if (fresult == FR_OK)
        return true;
    // f_getcwd gives FR_NOT_ENOUGH_CORE when the path does not fit buf.
    *err = fresult == FR_NOT_ENOUGH_CORE ? API_ERANGE : fresult_to_api(fresult);
    return false;
}

static bool drive_setlabel(const char *path, api_errno *err)
{
    return fat_ok(f_setlabel((const TCHAR *)path), err);
}

static bool drive_getlabel(const char *path, char *label, size_t size, api_errno *err)
{
    /* FF_FS_EXFAT is RP6502_EXFAT, which host/pico/CMakeLists.txt pins to 0.
     * With it off, f_getlabel writes at most the 12 bytes core/api/dir.c
     * passes. */
    (void)size;
    DWORD vsn;
    return fat_ok(f_getlabel((const TCHAR *)path, (TCHAR *)label, &vsn), err);
}

static std_rw_result drive_getfree(const char *path, uint32_t *tot_sect, uint32_t *fre_sect,
                                   api_errno *err)
{
    DWORD fre_clust;
    FATFS *fs;
    if (!fat_ok(f_getfree((const TCHAR *)path, &fre_clust, &fs), err))
        return STD_ERROR;
    /* n_fatent counts entries 0 and 1, which are reserved and hold no data. */
    uint64_t tot = (uint64_t)(fs->n_fatent - 2) * fs->csize;
    uint64_t fre = (uint64_t)fre_clust * fs->csize;
    *tot_sect = tot > 0xFFFFFFFF ? 0xFFFFFFFF : (uint32_t)tot;
    *fre_sect = fre > 0xFFFFFFFF ? 0xFFFFFFFF : (uint32_t)fre;
    return STD_OK;
}

/* A FatFs DIR does not keep its path, so a machine that makes savestates
 * keeps it (RP6502_SST). */
static bool drive_dir_path(int des, char *buf, size_t size)
{
#ifdef RP6502_SST
    if (!dir_paths[des] || strlen(dir_paths[des]) >= size)
        return false;
    strcpy(buf, dir_paths[des]);
    return true;
#else
    (void)des, (void)buf, (void)size;
    return false;
#endif
}

/* SAVE: with no .sav, which FatFs has not asked for yet, is at its root,
 * and is not read to say so or to be set there again, so a savestate, which
 * asks for its folder and sets it again, makes no .sav. Once FatFs has
 * asked, every call goes to it, and one that could not make the .sav fails
 * them all alike. */
static bool save_at_root(const char *path)
{
    path = fat_after_drive(path);
    return !path[0] || ((path[0] == '/' || path[0] == '\\') && !path[1]);
}

static bool save_chdir(const char *path, api_errno *err)
{
    if (!fat_save_unused() || !save_at_root(path))
        return drive_chdir(path, err);
    f_chdrive((const TCHAR *)"SAVE:");
    return true;
}

static bool save_getcwd(char *buf, size_t size, api_errno *err)
{
    if (!fat_save_unused())
        return drive_getcwd(buf, size, err);
    if (size < sizeof "SAVE:/")
    {
        *err = API_ERANGE;
        return false;
    }
    strcpy(buf, "SAVE:/");
    return true;
}

#define FAT_DRIVE_OPS(is_portable, chdir_, getcwd_) \
    {                                               \
        .stat = drive_stat,                         \
        .unlink = drive_unlink,                     \
        .rename = drive_rename,                     \
        .mkdir = drive_mkdir,                       \
        .chdir = chdir_,                            \
        .chmod = drive_chmod,                       \
        .utime = drive_utime,                       \
        .getfree = drive_getfree,                   \
        .getcwd = getcwd_,                          \
        .getlabel = drive_getlabel,                 \
        .setlabel = drive_setlabel,                 \
        .opendir = drive_opendir,                   \
        .readdir = drive_readdir,                   \
        .closedir = drive_closedir,                 \
        .rewinddir = drive_rewinddir,               \
        .dir_path = drive_dir_path,                 \
        .portable = is_portable,                    \
    }

const drive_ops_t fat_drive = FAT_DRIVE_OPS(false, drive_chdir, drive_getcwd);
const drive_ops_t fat_save_drive = FAT_DRIVE_OPS(true, save_chdir, save_getcwd);
