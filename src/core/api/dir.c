/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * See osal/dir.h.
 */

#include "core/api/dir.h"
#include "machine.h"
#include "drivers.h"

#include <assert.h>
#include <string.h>

/* The rows of the STD table that are drives, which the savestate gives a
 * working directory each. */
#define DRIVE(ops) +1
#include "core/sys/driver_walk.h"
enum
{
    DIR_DRIVES = 0 DRIVERS_FORWARD(RP6502_STD_DRIVERS)
};
#include "core/sys/driver_walk_end.h"

/* The boot drive is one of them (std_init checks it is the last row). */
static_assert(DIR_DRIVES >= 1, "an STD table without a drive has no boot drive");

static int32_t tells[DIR_MAX_OPEN];

/* The row of the drive each directory descriptor is open on, plus one, and 0
 * for a free one. The descriptors are this file's, and each drive keeps the
 * directory itself in its own pool under the same number. */
static uint8_t dir_rows[DIR_MAX_OPEN];

/* The drive path goes to, or NULL for a device or a drive this machine does
 * not have. A NULL path is one the xstack did not hold, whose error the pop
 * has set. */
static const drive_ops_t *dir_drive(const char *path, uint8_t *row, api_errno *err)
{
    if (!path)
        return NULL;
    const drive_ops_t *d = std_drive_for(path, row);
    if (!d)
        *err = API_ENODEV;
    return d;
}

/* The drive an open directory is on, or NULL for a descriptor that is not
 * open. */
static const drive_ops_t *dir_open_on(int des, api_errno *err)
{
    if ((unsigned)des >= DIR_MAX_OPEN || !dir_rows[des])
    {
        *err = API_EBADF;
        return NULL;
    }
    return std_drive_at(dir_rows[des] - 1);
}

static void dir_close(int des)
{
    api_errno ignored;
    if (dir_rows[des])
        std_drive_at(dir_rows[des] - 1)->closedir(des, &ignored);
    dir_rows[des] = 0;
}

static void dir_push_stat(f_stat_t *info)
{
    /* The xstack grows downward, so the fields are pushed last first to land
     * in struct order for the 6502. */
    for (int i = F_NAME_MAX; i >= 0; i--)
        api_push_char(&info->fname[i]);
    for (int i = F_ALTNAME_MAX; i >= 0; i--)
        api_push_char(&info->altname[i]);
    api_push_uint8(&info->fattrib);
    api_push_uint16(&info->crtime);
    api_push_uint16(&info->crdate);
    api_push_uint16(&info->ftime);
    api_push_uint16(&info->fdate);
    api_push_uint32(&info->fsize);
}

/* err comes by pointer and is read here, after the call that sets it, because
 * C does not fix the order in which a call's arguments are evaluated. */
static bool dir_return(bool ok, const api_errno *err)
{
    return ok ? api_return_ax(0) : api_return_errno(*err);
}

/* End of directory is an empty name rather than an error, so it does not
 * advance the count. */
static bool dir_next(const drive_ops_t *d, int des, f_stat_t *info, api_errno *err)
{
    if (!d->readdir(des, info, err))
        return false;
    if (info->fname[0])
        tells[des]++;
    return true;
}

void dir_run(void)
{
    dir_stop();
    for (int i = 0; i < DIR_MAX_OPEN; i++)
        tells[i] = 0;
}

void dir_stop(void)
{
    for (int i = 0; i < DIR_MAX_OPEN; i++)
        dir_close(i);
}

void dir_reset(void)
{
    dir_run();
    dir_boot_drive();
}

/* A qualified path that the drive accepts makes its row the current drive.
 * An unqualified one is on the current drive already. */
bool dir_chdir(const char *path, api_errno *err)
{
    uint8_t row;
    const drive_ops_t *d = dir_drive(path, &row, err);
    if (!d || !d->chdir(path, err))
        return false;
    std_cur = row;
    return true;
}

/* The boot drive is the last row, the one std_cur starts as. Its own folder
 * is where it was, as a chdir of its bare name leaves it. */
void dir_boot_drive(void)
{
    size_t count;
    std_drivers(&count);
    std_cur = (uint8_t)(count - 1);
}

/* A savestate carries an open directory as a path and a count, because the
 * only position a drive here will take is a read per entry: a load reopens
 * the path and reads forward to the count. The path is absolute and names its
 * drive, so it routes the directory to its row again.
 *
 * The working directory of each drive follows, the current drive's last.
 * Each is absolute and names its drive, so the load chdirs them in order and
 * the last one makes its drive current again, with no row number carried.
 * The working directory of a drive that is the host's own is the host
 * process's, and a chdir of it moves the whole process, so it is restored
 * only by a load with no flags: SST_TRUSTED and SST_SHARED share that
 * process with something else. A load with flags chdirs to its bare drive
 * name instead, which changes the current drive and moves nothing.
 *
 * Under SST_SHARED the savestate is sent to another machine for netplay, and
 * a path under one player's home directory may not exist on the other
 * player's machine. So the directories open on the host's own drives are
 * written empty, and those drives' working directories as their bare names.
 * Loading such a state leaves the host's own open directories as they are,
 * though the entry counts still come from the state. A portable drive,
 * SAVE:, is the same on every machine, so its open directories and its
 * working directory are carried and restored whatever the flags; when the
 * other machine's SAVE: lacks the folder, the load is refused, as it is for
 * a SAVE: file that will not reopen. A working directory that getcwd returns
 * with character 127, which a chdir refuses, is written as its bare drive
 * name too. One that getcwd cannot give is written empty and left alone,
 * and when that is the current drive's, the load makes the boot drive
 * current, since only a host's own drive fails so, and on every machine
 * with a savestate that is the boot drive.
 *
 * The row stays version 1. A machine with one drive writes the one working
 * directory it always did, so its older savestates still load, and on one
 * with more the row is larger, which the manifest refuses. */
#define DIR_SLOT (API_PATH_MAX + 1)

/* The drive name that starts an absolute path, which ends at its ':'. */
static void dir_bare(char *path)
{
    char *colon = strchr(path, ':');
    if (colon)
        colon[1] = 0;
}

static void dir_cwd_put(sst_cursor_t *c, unsigned flags, const drive_ops_t *d)
{
    char cwd[DIR_SLOT];
    api_errno err;
    if (!d->getcwd(cwd, sizeof cwd, &err))
        cwd[0] = 0;
    else if (!d->portable && (flags & SST_SHARED || strchr(cwd, 0x7F)))
        dir_bare(cwd);
    sst_put_str(c, cwd, DIR_SLOT);
}

static void dir_paths_put(sst_cursor_t *c, unsigned flags)
{
    for (int i = 0; i < DIR_MAX_OPEN; i++)
    {
        char path[DIR_SLOT];
        const drive_ops_t *d = dir_rows[i] ? std_drive_at(dir_rows[i] - 1) : NULL;
        bool open = d && (d->portable || !(flags & SST_SHARED)) &&
                    d->dir_path(i, path, sizeof path);
        sst_put_bool(c, open);
        sst_put_str(c, open ? path : "", DIR_SLOT);
    }
    if (DIR_DRIVES > 1)
    {
        /* DIR_DRIVES counts the rows of this machine's table, which is the
         * table std_drivers returns. */
        size_t count;
        std_drivers(&count);
        int others = 0;
        for (size_t row = 0; row < count; row++)
        {
            const drive_ops_t *d = std_drive_at((uint8_t)row);
            if (d && row != std_cur && ++others < DIR_DRIVES)
                dir_cwd_put(c, flags, d);
        }
        if (others != DIR_DRIVES - 1)
        {
            sst_fail(c);
            return;
        }
    }
    dir_cwd_put(c, flags, std_drive_at(std_cur));
}

static bool dir_paths_get(sst_cursor_t *c, unsigned flags)
{
    bool open[DIR_MAX_OPEN];
    const char *paths[DIR_MAX_OPEN];
    for (int i = 0; i < DIR_MAX_OPEN; i++)
    {
        open[i] = sst_get_bool(c);
        paths[i] = sst_view_str(c, DIR_SLOT);
    }
    const char *cwds[DIR_DRIVES];
    for (int i = 0; i < DIR_DRIVES; i++)
        cwds[i] = sst_view_str(c, DIR_SLOT);
    if (!sst_ok(c))
        return false;

    api_errno err;
    /* With one drive, it is current already, and its folder is all there is
     * to restore. */
    if (DIR_DRIVES == 1 && cwds[0][0] && (!flags || std_drive_at(std_cur)->portable) &&
        !dir_chdir(cwds[0], &err))
        return sst_refuse(c, "the working directory is gone");
    for (int i = 0; DIR_DRIVES > 1 && i < DIR_DRIVES; i++)
    {
        if (!cwds[i][0])
            continue;
        uint8_t row;
        const drive_ops_t *d = std_drive_for(cwds[i], &row);
        /* A netplay peer's own drive may have a name this machine's lacks,
         * as a Windows letter has on POSIX, and stands for this machine's
         * own drive, the boot drive. */
        if (!d && flags)
        {
            dir_boot_drive();
            continue;
        }
        if (!d)
            return sst_refuse(c, "a working directory is on no drive");
        const char *cwd = cwds[i];
        char bare[DIR_SLOT];
        if (flags && !d->portable)
        {
            strcpy(bare, cwd);
            dir_bare(bare);
            cwd = bare;
        }
        if (!dir_chdir(cwd, &err))
            return sst_refuse(c, "the working directory is gone");
    }
    if (DIR_DRIVES > 1 && !cwds[DIR_DRIVES - 1][0])
        dir_boot_drive();
    for (int i = 0; i < DIR_MAX_OPEN; i++)
    {
        /* Under SST_SHARED a directory open on the host's own drive is
         * this machine's, and the state has none in its place. */
        if (flags & SST_SHARED && !open[i] && dir_rows[i] &&
            !std_drive_at(dir_rows[i] - 1)->portable)
            continue;
        dir_close(i);
        if (!open[i])
            continue;
        uint8_t row;
        const drive_ops_t *d = dir_drive(paths[i], &row, &err);
        if (!d || !d->opendir(i, paths[i], &err))
            return sst_refuse(c, "an open directory is gone");
        dir_rows[i] = (uint8_t)(row + 1);
        /* POSIX does not promise a host lists a directory in the same order
         * twice, so this winds to the same count and not to the same
         * entries. */
        f_stat_t info;
        for (int32_t n = 0; n < tells[i]; n++)
            if (!d->readdir(i, &info, &err) || !info.fname[0])
                return sst_refuse(c, "an open directory has fewer entries");
    }
    return true;
}

/* The open directories themselves are the drives', which keep them in
 * osal/<host>/dir.c; dir_paths_put names them, and dir_rows is routed again
 * from those names. */
#define DIR_SST(X)                                                        \
    X(U32S, tells)                                                        \
    X(FN, dir_paths_put, dir_paths_get,                                   \
      DIR_MAX_OPEN * (1 + DIR_SLOT) + DIR_DRIVES * DIR_SLOT, 1)           \
    X(SKIP, dir_rows, "routed again from the absolute path at reopen")
SST_TABLE(dir, DIR_SST)

bool HOST_IN_FLASH_FUNC dir_api_stat(void)
{
    api_errno err;
    const char *path = api_pop_path_end(&err);
    uint8_t row;
    const drive_ops_t *d = dir_drive(path, &row, &err);
    f_stat_t info;
    if (!d || !d->stat(path, &info, &err))
        return api_return_errno(err);
    dir_push_stat(&info);
    return api_return_ax(0);
}

bool HOST_IN_FLASH_FUNC dir_api_opendir(void)
{
    const char *path = api_pop_str_end(API_PATH_MAX);
    api_errno err = API_EINVAL;
    if (!path)
        return api_return_errno(err);
    int des = 0;
    while (dir_rows[des])
        if (++des == DIR_MAX_OPEN)
            return api_return_errno(API_EMFILE);
    uint8_t row;
    const drive_ops_t *d = dir_drive(path, &row, &err);
    if (!d || !d->opendir(des, path, &err))
        return api_return_errno(err);
    dir_rows[des] = (uint8_t)(row + 1);
    tells[des] = 0;
    return api_return_ax((uint16_t)des);
}

bool HOST_IN_FLASH_FUNC dir_api_readdir(void)
{
    if (xstack_ptr != XSTACK_SIZE)
        return api_return_errno(API_EINVAL);
    int des = API_A;
    api_errno err;
    const drive_ops_t *d = dir_open_on(des, &err);
    f_stat_t info;
    if (!d || !dir_next(d, des, &info, &err))
        return api_return_errno(err);
    dir_push_stat(&info);
    return api_return_ax(0);
}

bool HOST_IN_FLASH_FUNC dir_api_closedir(void)
{
    int des = API_A;
    api_errno err;
    const drive_ops_t *d = dir_open_on(des, &err);
    if (!d)
        return api_return_errno(err);
    bool ok = d->closedir(des, &err);
    dir_rows[des] = 0;
    return dir_return(ok, &err);
}

bool HOST_IN_FLASH_FUNC dir_api_telldir(void)
{
    int des = API_A;
    api_errno err;
    if (!dir_open_on(des, &err))
        return api_return_errno(err);
    return api_return_axsreg((uint32_t)tells[des]);
}

bool HOST_IN_FLASH_FUNC dir_api_seekdir(void)
{
    int des = API_A;
    int32_t loc;
    if (!api_pop_int32_end(&loc))
        return api_return_errno(API_EINVAL);
    api_errno err;
    const drive_ops_t *d = dir_open_on(des, &err);
    if (!d)
        return api_return_errno(err);
    if (loc < 0)
        return api_return_errno(API_EINVAL);
    if (tells[des] > loc)
    {
        if (!d->rewinddir(des, &err))
            return api_return_errno(err);
        tells[des] = 0;
    }
    while (tells[des] < loc)
    {
        f_stat_t info;
        if (!dir_next(d, des, &info, &err))
            return api_return_errno(err);
        if (!info.fname[0])
            return api_return_errno(API_EINVAL);
    }
    return api_return_ax(0);
}

bool HOST_IN_FLASH_FUNC dir_api_rewinddir(void)
{
    int des = API_A;
    api_errno err;
    const drive_ops_t *d = dir_open_on(des, &err);
    if (!d || !d->rewinddir(des, &err))
        return api_return_errno(err);
    tells[des] = 0;
    return api_return_ax(0);
}

bool HOST_IN_FLASH_FUNC dir_api_remove(void)
{
    api_errno err;
    const char *path = api_pop_path_end(&err);
    uint8_t row;
    const drive_ops_t *d = dir_drive(path, &row, &err);
    return dir_return(d && d->unlink(path, &err), &err);
}

/* A rename stays on one drive, as rename(2) stays on one filesystem. */
bool HOST_IN_FLASH_FUNC dir_api_rename(void)
{
    /* The xstack holds newname, then oldname, which is the reverse of the
     * order a drive's rename takes them. */
    const char *newname = api_pop_str(API_PATH_MAX);
    const char *oldname = newname ? api_pop_str_end(API_PATH_MAX) : NULL;
    if (!oldname)
        return api_return_errno(API_EINVAL);
    if (!oldname[0] || !newname[0])
        return api_return_errno(API_ENOENT);
    api_errno err;
    uint8_t row, new_row;
    const drive_ops_t *d = dir_drive(oldname, &row, &err);
    if (d && (!dir_drive(newname, &new_row, &err) || new_row != row))
    {
        err = API_ENODEV;
        d = NULL;
    }
    return dir_return(d && d->rename(oldname, newname, &err), &err);
}

bool HOST_IN_FLASH_FUNC dir_api_chmod(void)
{
    uint8_t mask = API_A;
    uint8_t attr;
    if (!api_pop_uint8(&attr))
        return api_return_errno(API_EINVAL);
    api_errno err;
    const char *path = api_pop_path_end(&err);
    uint8_t row;
    const drive_ops_t *d = dir_drive(path, &row, &err);
    return dir_return(d && d->chmod(path, attr, mask, &err), &err);
}

bool HOST_IN_FLASH_FUNC dir_api_utime(void)
{
    /* All four fields are taken whether or not this drive stores creation
     * times, because the 6502 sent all four: crtime in the registers and the
     * other three on the xstack. */
    f_stat_t info;
    info.crtime = API_AX;
    if (!api_pop_uint16(&info.crdate) ||
        !api_pop_uint16(&info.ftime) ||
        !api_pop_uint16(&info.fdate))
        return api_return_errno(API_EINVAL);
    api_errno err;
    const char *path = api_pop_path_end(&err);
    uint8_t row;
    const drive_ops_t *d = dir_drive(path, &row, &err);
    return dir_return(d && d->utime(path, &info, &err), &err);
}

bool HOST_IN_FLASH_FUNC dir_api_mkdir(void)
{
    api_errno err;
    const char *path = api_pop_path_end(&err);
    uint8_t row;
    const drive_ops_t *d = dir_drive(path, &row, &err);
    return dir_return(d && d->mkdir(path, &err), &err);
}

bool HOST_IN_FLASH_FUNC dir_api_chdir(void)
{
    api_errno err;
    const char *path = api_pop_path_end(&err);
    return dir_return(dir_chdir(path, &err), &err);
}

/* The drive writes the path at the bottom of the xstack; it is relocated to
 * the top so the 6502 pops it in order. */
bool HOST_IN_FLASH_FUNC dir_api_getcwd(void)
{
    if (xstack_ptr != XSTACK_SIZE)
        return api_return_errno(API_EINVAL);
    api_errno err;
    bool ok = std_drive_at(std_cur)->getcwd((char *)xstack, XSTACK_SIZE, &err);
    if (!ok)
        return api_return_errno(err);
    uint16_t len = (uint16_t)strlen((char *)xstack);
    if (len > API_PATH_MAX) /* longer than any path an op accepts */
        return api_return_errno(API_ERANGE);
    for (uint16_t i = len; i;)
        xstack[--xstack_ptr] = xstack[--i];
    return api_return_ax(len);
}

// Returns the text after the drive name, or NULL when the path has none.
static const char *dir_after_drive(const char *path)
{
    const char *colon = path ? strchr(path, ':') : NULL;
    return colon && colon != path ? colon + 1 : NULL;
}

bool HOST_IN_FLASH_FUNC dir_api_setlabel(void)
{
    const char *path = api_pop_str_end(API_PATH_MAX);
    api_errno err = API_EINVAL;
    uint8_t row;
    const drive_ops_t *d = dir_after_drive(path) ? dir_drive(path, &row, &err) : NULL;
    return dir_return(d && d->setlabel(path, &err), &err);
}

bool HOST_IN_FLASH_FUNC dir_api_getlabel(void)
{
    const char *path = api_pop_str_end(API_PATH_MAX);
    const char *rest = dir_after_drive(path);
    char label[12];
    api_errno err = API_EINVAL;
    uint8_t row;
    const drive_ops_t *d = rest && !*rest ? dir_drive(path, &row, &err) : NULL;
    if (!d || !d->getlabel(path, label, sizeof(label), &err))
        return api_return_errno(err);
    size_t len = strlen(label);
    for (size_t i = len; i;)
        api_push_char(&label[--i]);
    return api_return_ax((uint16_t)len);
}

/* The path goes back on the xstack while a drive's getfree returns
 * STD_PENDING, because the op is dispatched again with it. */
bool HOST_IN_FLASH_FUNC dir_api_getfree(void)
{
    size_t at = xstack_ptr;
    const char *path = api_pop_str_end(API_PATH_MAX);
    uint32_t tot_sect, fre_sect;
    api_errno err = API_EINVAL;
    uint8_t row;
    const drive_ops_t *d = dir_drive(path, &row, &err);
    std_rw_result r = d ? d->getfree(path, &tot_sect, &fre_sect, &err) : STD_ERROR;
    if (r == STD_PENDING)
    {
        xstack_ptr = at;
        return api_working();
    }
    if (r == STD_ERROR)
        return api_return_errno(err);
    api_push_uint32(&tot_sect);
    api_push_uint32(&fre_sect);
    return api_return_ax(0);
}
