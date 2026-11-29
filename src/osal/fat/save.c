/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * See save.h.
 */

#include "osal/fat/save.h"
#include "core/api/proc.h"
#include "core/rom/rom.h"
#include "core/str/str.h"
#include "host/host.h"
#include "osal/dir.h"
#include "osal/fs.h"
#include <string.h>
#include <strings.h>

static FATFS save_fs;
/* The argv[0] whose .sav is mounted, empty with nothing mounted, and the
 * .sav's host path, which the block device keeps for the first write. They
 * are kept here, not on a heap, since the Pico gives its heap to the
 * monitor's history. */
static char save_rom[SAVE_FILE_MAX];
static char save_file[SAVE_FILE_MAX];

/* A savestate holds whether SAVE: was mounted. Its .sav is the one of the
 * program the state runs, which the CHAN row has put back by then, and
 * what the .sav holds is not in the state. */
static void save_put(sst_cursor_t *c, unsigned flags)
{
    (void)flags;
    sst_put_bool(c, save_rom[0] != 0);
}

/* A refusal of a savestate load, as the other rows word theirs. */
static const char *save_refusal(save_why_t why)
{
    switch (why)
    {
    case SAVE_READ_ONLY:
        return "save file read-only";
    case SAVE_IN_USE:
        return "save file in use by another emulator";
    case SAVE_INVALID:
        return "save file invalid";
    default:
        return "save file unreadable";
    }
}

/* The SAVE: of the program that runs stays mounted, so a frontend that loads
 * a state every frame does not mount it each time. The STD and DIR rows that
 * follow close and reopen what is open on it. Under SST_SHARED the state
 * comes from a netplay peer, whose argv[0] names the content as that peer
 * has it, so a machine keeps its own SAVE: whatever the peer's program is
 * called. Otherwise a load of another program's state mounts that
 * program's .sav, as its launch would, and refuses for the reason the
 * launch would have printed. */
static bool save_get(sst_cursor_t *c, unsigned flags)
{
    bool mounted = sst_get_bool(c);
    if (!sst_ok(c))
        return false;
    if (!mounted)
    {
        save_unmount();
        return true;
    }
    const char *rom = proc_running();
    if (!rom[0])
        return sst_refuse(c, "SAVE: is mounted with no program running");
    if (save_rom[0] && ((flags & SST_SHARED) || strcmp(save_rom, rom) == 0))
        return true;
    save_why_t why = save_mount(rom);
    return why == SAVE_MOUNTED || sst_refuse(c, save_refusal(why));
}

#define SAVE_SST(X)                                                       \
    X(SKIP, save_fs, "mounted again from the running program")            \
    X(FN, save_put, save_get, 1, 1)                                       \
    X(IN_FN, save_rom)                                                    \
    X(SKIP, save_file, "named again from the running program")            \
    X(SKIP, fat_save_drive, "fixed at build")
SST_TABLE(save, SAVE_SST)

/* The separators of a host path. A '\\' is one only on Windows: elsewhere a
 * file's name may hold it. */
static bool save_host_sep(char c)
{
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

/* path, the host path of a ROM file in a buffer of size bytes, made the
 * path of its .sav in place. */
static bool save_as_sav(char *path, size_t size)
{
    char *base = path;
    for (char *p = path; *p; p++)
        if (save_host_sep(*p))
            base = p + 1;
    size_t len = strlen(base);
    if (len > 7 && strcasecmp(base + len - 7, ".rp6502") == 0)
        len -= 7;
    if (!len || (size_t)(base - path) + len + sizeof ".sav" > size)
        return false;
    strcpy(base + len, ".sav");
    return true;
}

bool save_file_in(char *buf, size_t size, const char *folder, const char *rom_file)
{
    const char *base = rom_file;
    for (const char *p = rom_file; *p; p++)
        if (save_host_sep(*p))
            base = p + 1;
    size_t dir = strlen(folder);
    bool sep = dir && !save_host_sep(folder[dir - 1]);
    if (dir + sep + strlen(base) >= size)
        return false;
    memcpy(buf, folder, dir);
    if (sep)
        buf[dir] = '/';
    strcpy(buf + dir + sep, base);
    return save_as_sav(buf, size);
}

static bool save_copy(char *buf, size_t size, const char *path)
{
    size_t len = strlen(path);
    if (len >= size)
        return false;
    memcpy(buf, path, len + 1);
    return true;
}

/* The .sav of rom, into buf: the host's own when it names one, otherwise
 * beside the ROM file. rom is absolute, made so when the program started,
 * so the .sav is found where it is even after the program has moved the
 * working directory. A ":name" is the host file installed under it, whose
 * own name, not the ":name", names the .sav. An installed ROM that is no
 * host file, as the Pico keeps them in its flash, has its .sav in the
 * working directory, and with no working directory, as on a Pico with no
 * USB drive, its .sav has nowhere to go: buf is empty. */
static bool save_file_of(const char *rom, char *buf, size_t size)
{
    const char *named = host_save_file();
    if (named)
        return save_copy(buf, size, named);
    const char *host = rom_alias_resolve(rom);
    if (host)
        return save_copy(buf, size, host) && save_as_sav(buf, size);
    if (rom[0] != ':')
        return fs_host_path(rom, buf, size) && save_as_sav(buf, size);
    if (!fs_host_path(rom + 1, buf, size))
        buf[0] = 0;
    return !buf[0] || save_as_sav(buf, size);
}

static save_why_t save_why(sav_back_t found)
{
    switch (found)
    {
    case SAV_BACK_READONLY:
        return SAVE_READ_ONLY;
    case SAV_BACK_HELD:
        return SAVE_IN_USE;
    default:
        return SAVE_UNREADABLE;
    }
}

save_why_t save_mount(const char *rom)
{
    save_unmount();
    if (!save_file_of(rom, save_file, sizeof save_file) ||
        !save_copy(save_rom, sizeof save_rom, rom))
        return SAVE_UNREADABLE;
    uint32_t size = 0;
    sav_back_t found = save_file[0] ? sav_back_open(save_file, false, &size)
                                    : SAV_BACK_ABSENT;
    if (found == SAV_BACK_ABSENT && save_file[0] && std_only_portable())
        found = sav_back_creatable(save_file);
    if (found != SAV_BACK_OPEN && found != SAV_BACK_ABSENT)
    {
        save_rom[0] = 0;
        return save_why(found);
    }
    sav_disk_attach(save_file[0] ? save_file : NULL, found == SAV_BACK_OPEN, size);
    /* Mounted now, so a .sav that holds no volume stops the launch. With
     * none, the volume is the template, and the mount reads only that. */
    FRESULT fr = f_mount(&save_fs, "SAVE:", 1);
    if (fr == FR_OK)
        return SAVE_MOUNTED;
    save_unmount();
    return fr == FR_NO_FILESYSTEM ? SAVE_INVALID : SAVE_UNREADABLE;
}

void save_unmount(void)
{
    if (!save_rom[0])
        return;
    fat_release(&save_fs);
    f_unmount("SAVE:");
    sav_disk_detach();
    save_rom[0] = 0;
}

const char *save_launch(const char *argv0)
{
    switch (save_mount(argv0))
    {
    case SAVE_MOUNTED:
        return NULL;
    case SAVE_READ_ONLY:
        return S(STR_ERR_SAVE_READ_ONLY);
    case SAVE_IN_USE:
        return S(STR_ERR_SAVE_IN_USE);
    case SAVE_INVALID:
        return S(STR_ERR_SAVE_INVALID);
    default:
        return S(STR_ERR_SAVE_UNREADABLE);
    }
}

/* ---- The row: every path names SAVE: before FatFs sees it ---- */

#define SAVE_PATH_MAX (sizeof "SAVE:" - 1 + API_PATH_MAX + 1)

/* path, which a program may give without a drive name when SAVE: is the
 * current drive, with SAVE: in front of it in buf when it has none. One
 * longer than the API passes is cut to nothing, which every call
 * refuses. */
static const char *save_path(const char *path, char buf[SAVE_PATH_MAX])
{
    if (path[strcspn(path, ":/\\")] == ':')
        return path;
    size_t len = strlen(path);
    if (len > API_PATH_MAX)
        len = 0;
    memcpy(buf, "SAVE:", 5);
    memcpy(buf + 5, path, len);
    buf[5 + len] = 0;
    return buf;
}

bool fat_save_handles(const char *path)
{
    return strncasecmp(path, "SAVE:", 5) == 0;
}

int fat_save_open(const char *path, uint8_t flags, api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    return fat_std_open(save_path(path, buf), flags, err);
}

/* A sync returns once what it wrote is kept. Where the host stores it in
 * the background, the web's, that is after the store, and a store that
 * fails is EIO. */
std_rw_result fat_save_sync(int desc, api_errno *err)
{
    std_rw_result result = fat_std_sync(desc, err);
    if (result != STD_OK)
        return result;
    switch (sav_disk_kept())
    {
    case SAV_KEEPING:
        return STD_PENDING;
    case SAV_LOST:
        *err = API_EIO;
        return STD_ERROR;
    default:
        return STD_OK;
    }
}

static bool save_stat(const char *path, f_stat_t *info, api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    return fat_drive_stat(save_path(path, buf), info, err);
}

static bool save_unlink(const char *path, api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    return fat_drive_unlink(save_path(path, buf), err);
}

static bool save_rename(const char *oldname, const char *newname, api_errno *err)
{
    char old_buf[SAVE_PATH_MAX], new_buf[SAVE_PATH_MAX];
    return fat_drive_rename(save_path(oldname, old_buf), save_path(newname, new_buf), err);
}

static bool save_mkdir(const char *path, api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    return fat_drive_mkdir(save_path(path, buf), err);
}

/* f_chdir moves the folder of the volume the path names and leaves FatFs's
 * current volume alone. */
static bool save_chdir(const char *path, api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    path = save_path(path, buf);
    if (!fat_path_ok(path, err))
        return false;
    FRESULT fr = f_chdir((const TCHAR *)path);
    if (fr != FR_OK)
        *err = fresult_to_api(fr);
    return fr == FR_OK;
}

static bool save_chmod(const char *path, uint8_t attr, uint8_t mask, api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    return fat_drive_chmod(save_path(path, buf), attr, mask, err);
}

static bool save_utime(const char *path, const f_stat_t *info, api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    return fat_drive_utime(save_path(path, buf), info, err);
}

static std_rw_result save_getfree(const char *path, uint32_t *tot_sect, uint32_t *fre_sect,
                                  api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    return fat_drive_getfree(save_path(path, buf), tot_sect, fre_sect, err);
}

static bool save_getcwd(char *buf, size_t size, api_errno *err)
{
    if (size < sizeof "SAVE:/")
    {
        *err = API_ERANGE;
        return false;
    }
    strcpy(buf, "SAVE:");
    return fat_getcwd(buf, size, err);
}

static bool save_opendir(int des, const char *path, api_errno *err)
{
    char buf[SAVE_PATH_MAX];
    return fat_drive_opendir(des, save_path(path, buf), err);
}

/* SAVE: is the same on every machine, so its folders travel in a netplay
 * savestate (osal/dir.h). The calls on a descriptor, and the labels, whose
 * path core always gives with its drive name, are the FatFs drive's own. */
const drive_ops_t fat_save_drive = {
    .stat = save_stat,
    .unlink = save_unlink,
    .rename = save_rename,
    .mkdir = save_mkdir,
    .chdir = save_chdir,
    .chmod = save_chmod,
    .utime = save_utime,
    .getfree = save_getfree,
    .getcwd = save_getcwd,
    .getlabel = fat_drive_getlabel,
    .setlabel = fat_drive_setlabel,
    .opendir = save_opendir,
    .readdir = fat_drive_readdir,
    .closedir = fat_drive_closedir,
    .rewinddir = fat_drive_rewinddir,
    .dir_path = fat_drive_dir_path,
    .portable = true,
};
