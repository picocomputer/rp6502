/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The router between the rows of the STD table and core/api/dir.c, on a
 * table of two drives made up here, rows/drivers.h's B: and A:. Each drive
 * notes what it was asked, so a case can tell which one a call reached. */

#include "core/api/dir.h"
#include "core/api/std.h"
#include "osal/dir.h"
#include "osal/fs.h"
#include "rows.h"
#include "stdsys.h"
#include "utest.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define O_RD 0x01

typedef struct
{
    char name;
    char cwd[64];
    int opens, stats, renames;
    bool open[DIR_MAX_OPEN];
    char dir[DIR_MAX_OPEN][64];
    int next[DIR_MAX_OPEN];
    int reads; /* readdir calls, every slot */
    bool lost; /* getcwd fails, as a host's does for a folder deleted */
} fake_t;

static fake_t fake_a = {.name = 'A'}, fake_b = {.name = 'B'};

static void fake_clear(fake_t *f)
{
    char name = f->name;
    memset(f, 0, sizeof *f);
    f->name = name;
    strcpy(f->cwd, "/");
}

/* The path without this drive's name. */
static const char *fake_rest(fake_t *f, const char *path)
{
    return (path[0] | 0x20) == (f->name | 0x20) && path[1] == ':' ? path + 2 : path;
}

static bool fake_stat(fake_t *f, const char *path, f_stat_t *info, api_errno *err)
{
    (void)err;
    f->stats++;
    memset(info, 0, sizeof *info);
    snprintf(info->fname, sizeof info->fname, "%s", fake_rest(f, path));
    return true;
}

static bool fake_rename(fake_t *f, const char *o, const char *n, api_errno *err)
{
    (void)o, (void)n, (void)err;
    f->renames++;
    return true;
}

/* A name of no folder stays where it is, and "gone" is not there. */
static bool fake_chdir(fake_t *f, const char *path, api_errno *err)
{
    const char *rest = fake_rest(f, path);
    if (!strcmp(rest, "gone"))
    {
        *err = API_ENOENT;
        return false;
    }
    if (rest[0])
        snprintf(f->cwd, sizeof f->cwd, "%s", rest);
    return true;
}

static bool fake_getcwd(fake_t *f, char *buf, size_t size, api_errno *err)
{
    if (f->lost)
    {
        *err = API_ENOENT;
        return false;
    }
    snprintf(buf, size, "%c:%s", f->name, f->cwd);
    return true;
}

static bool fake_opendir(fake_t *f, int des, const char *path, api_errno *err)
{
    if (!strcmp(fake_rest(f, path), "gone"))
    {
        *err = API_ENOENT;
        return false;
    }
    f->open[des] = true;
    f->next[des] = 0;
    snprintf(f->dir[des], sizeof f->dir[des], "%c:%s", f->name, fake_rest(f, path));
    return true;
}

/* Two entries, then the end. */
static bool fake_readdir(fake_t *f, int des, f_stat_t *info, api_errno *err)
{
    (void)err;
    f->reads++;
    memset(info, 0, sizeof *info);
    if (f->next[des] < 2)
        snprintf(info->fname, sizeof info->fname, "e%d", f->next[des]++);
    return true;
}

static bool fake_closedir(fake_t *f, int des, api_errno *err)
{
    (void)err;
    f->open[des] = false;
    return true;
}

static bool fake_rewinddir(fake_t *f, int des, api_errno *err)
{
    (void)err;
    f->next[des] = 0;
    return true;
}

static bool fake_dir_path(fake_t *f, int des, char *buf, size_t size)
{
    snprintf(buf, size, "%s", f->dir[des]);
    return true;
}

static bool fake_ok(api_errno *err)
{
    (void)err;
    return true;
}

static bool fake_unlink(const char *path, api_errno *err)
{
    (void)path;
    return fake_ok(err);
}

static bool fake_chmod(const char *path, uint8_t attr, uint8_t mask, api_errno *err)
{
    (void)path, (void)attr, (void)mask;
    return fake_ok(err);
}

static bool fake_utime(const char *path, const f_stat_t *info, api_errno *err)
{
    (void)path, (void)info;
    return fake_ok(err);
}

static std_rw_result fake_getfree(const char *path, uint32_t *tot, uint32_t *fre,
                                  api_errno *err)
{
    (void)path, (void)err;
    *tot = *fre = 0;
    return STD_OK;
}

static bool fake_getlabel(const char *path, char *label, size_t size, api_errno *err)
{
    (void)path, (void)err;
    snprintf(label, size, "L");
    return true;
}

static bool fake_setlabel(const char *path, api_errno *err)
{
    (void)path;
    return fake_ok(err);
}

#define FAKE_DRIVE(n, f)                                                                         \
    bool rows_##n##_handles(const char *path)                                                    \
    {                                                                                            \
        return !strncasecmp(path, (char[]){(f).name, ':', 0}, 2);                                \
    }                                                                                            \
    int rows_##n##_open(const char *path, uint8_t flags, api_errno *err)                         \
    {                                                                                            \
        (void)path, (void)flags, (void)err;                                                      \
        return (f).opens++;                                                                      \
    }                                                                                            \
    static bool n##_stat(const char *p, f_stat_t *i, api_errno *e) { return fake_stat(&(f), p, i, e); } \
    static bool n##_rename(const char *o, const char *nn, api_errno *e) { return fake_rename(&(f), o, nn, e); } \
    static bool n##_chdir(const char *p, api_errno *e) { return fake_chdir(&(f), p, e); }       \
    static bool n##_getcwd(char *b, size_t s, api_errno *e) { return fake_getcwd(&(f), b, s, e); } \
    static bool n##_opendir(int d, const char *p, api_errno *e) { return fake_opendir(&(f), d, p, e); } \
    static bool n##_readdir(int d, f_stat_t *i, api_errno *e) { return fake_readdir(&(f), d, i, e); } \
    static bool n##_closedir(int d, api_errno *e) { return fake_closedir(&(f), d, e); }        \
    static bool n##_rewinddir(int d, api_errno *e) { return fake_rewinddir(&(f), d, e); }      \
    static bool n##_dir_path(int d, char *b, size_t s) { return fake_dir_path(&(f), d, b, s); } \
    const drive_ops_t rows_##n##_drive = {                                                       \
        .stat = n##_stat,                                                                        \
        .unlink = fake_unlink,                                                                   \
        .rename = n##_rename,                                                                    \
        .mkdir = fake_unlink,                                                                    \
        .chdir = n##_chdir,                                                                      \
        .chmod = fake_chmod,                                                                     \
        .utime = fake_utime,                                                                     \
        .getfree = fake_getfree,                                                                 \
        .getcwd = n##_getcwd,                                                                    \
        .getlabel = fake_getlabel,                                                               \
        .setlabel = fake_setlabel,                                                               \
        .opendir = n##_opendir,                                                                  \
        .readdir = n##_readdir,                                                                  \
        .closedir = n##_closedir,                                                                \
        .rewinddir = n##_rewinddir,                                                              \
        .dir_path = n##_dir_path,                                                                \
    };

FAKE_DRIVE(a, fake_a)
FAKE_DRIVE(b, fake_b)

std_rw_result rows_close(int desc, api_errno *err)
{
    (void)desc, (void)err;
    return STD_OK;
}

/* Both drives empty and A: current, as at boot. */
static void fresh(void)
{
    dir_stop();
    std_reset();
    fake_clear(&fake_a);
    fake_clear(&fake_b);
    api_errno err;
    dir_chdir("A:", &err);
    api_set_errno_opt(2); /* llvm-mos's numbers, which tell errors apart */
}

static uint16_t rows_errno(api_errno e)
{
    return api_platform_errno(e);
}

static int rows_chdir(const char *path)
{
    dsys_path(path);
    dir_api_chdir();
    return dsys_ax();
}

static int rows_stat(const char *path)
{
    dsys_path(path);
    dir_api_stat();
    int r = dsys_ax();
    xstack_ptr = XSTACK_SIZE;
    return r;
}

static int rows_opendir(const char *path)
{
    dsys_path(path);
    dir_api_opendir();
    return dsys_ax();
}

static int rows_readdir(int des, char *name, size_t size)
{
    dsys_des(des);
    dir_api_readdir();
    int r = dsys_ax();
    if (r == 0)
    {
        f_stat_t info;
        dsys_filinfo(&info);
        snprintf(name, size, "%s", info.fname);
    }
    xstack_ptr = XSTACK_SIZE;
    return r;
}

static int rows_closedir(int des)
{
    dsys_des(des);
    dir_api_closedir();
    return dsys_ax();
}

static int rows_rename(const char *oldname, const char *newname)
{
    size_t no = strlen(oldname) + 1, nn = strlen(newname) + 1;
    xstack_ptr = (uint16_t)(XSTACK_SIZE - no - nn);
    memcpy(&xstack[xstack_ptr], newname, nn);
    memcpy(&xstack[xstack_ptr + nn], oldname, no);
    dir_api_rename();
    return dsys_ax();
}

static void rows_getcwd(char *buf, size_t size)
{
    xstack_ptr = XSTACK_SIZE;
    dir_api_getcwd();
    dsys_str(buf, size);
    xstack_ptr = XSTACK_SIZE;
}

UTEST(rows, the_last_row_is_the_boot_drive)
{
    fresh();
    size_t count;
    std_drivers(&count);
    ASSERT_EQ((size_t)std_cur, count - 1);
    ASSERT_TRUE(std_drive_at(std_cur) == &rows_a_drive);
}

UTEST(rows, an_unqualified_path_lands_on_the_current_drive)
{
    fresh();
    int fd = ssys_open("x", O_RD);
    ASSERT_TRUE(fd >= 0);
    ssys_close(fd);
    ASSERT_EQ(fake_a.opens, 1);
    ASSERT_EQ(fake_b.opens, 0);

    ASSERT_EQ(rows_stat("x"), 0);
    ASSERT_EQ(fake_a.stats, 1);
    ASSERT_EQ(fake_b.stats, 0);

    int des = rows_opendir("d");
    ASSERT_TRUE(des >= 0);
    ASSERT_TRUE(fake_a.open[des]);
    ASSERT_FALSE(fake_b.open[des]);
    ASSERT_EQ(rows_closedir(des), 0);
}

UTEST(rows, a_qualified_path_lands_on_its_drive)
{
    fresh();
    int fd = ssys_open("B:x", O_RD);
    ASSERT_TRUE(fd >= 0);
    ssys_close(fd);
    ASSERT_EQ(fake_b.opens, 1);
    ASSERT_EQ(rows_stat("b:/x"), 0);
    ASSERT_EQ(fake_b.stats, 1);
    ASSERT_EQ(fake_a.opens + fake_a.stats, 0);
}

UTEST(rows, chdir_to_a_drive_makes_it_current)
{
    fresh();
    ASSERT_EQ(rows_chdir("B:"), 0);
    ASSERT_TRUE(std_drive_at(std_cur) == &rows_b_drive);
    int fd = ssys_open("x", O_RD);
    ASSERT_TRUE(fd >= 0);
    ssys_close(fd);
    ASSERT_EQ(fake_b.opens, 1);
    ASSERT_EQ(fake_a.opens, 0);
    ASSERT_EQ(rows_stat("x"), 0);
    ASSERT_EQ(fake_b.stats, 1);
    int des = rows_opendir("d");
    ASSERT_TRUE(des >= 0);
    ASSERT_TRUE(fake_b.open[des]);
    rows_closedir(des);
}

UTEST(rows, getcwd_is_the_current_drives)
{
    fresh();
    char cwd[64];
    ASSERT_EQ(rows_chdir("A:/top"), 0);
    rows_getcwd(cwd, sizeof cwd);
    ASSERT_STREQ(cwd, "A:/top");
    ASSERT_EQ(rows_chdir("B:/sub"), 0);
    rows_getcwd(cwd, sizeof cwd);
    ASSERT_STREQ(cwd, "B:/sub");
    /* A drive name alone goes back to that drive's own folder. */
    ASSERT_EQ(rows_chdir("A:"), 0);
    rows_getcwd(cwd, sizeof cwd);
    ASSERT_STREQ(cwd, "A:/top");
    /* An unqualified chdir stays on the current drive. */
    ASSERT_EQ(rows_chdir("/next"), 0);
    rows_getcwd(cwd, sizeof cwd);
    ASSERT_STREQ(cwd, "A:/next");
    ASSERT_STREQ(fake_b.cwd, "/sub");
}

UTEST(rows, a_failed_chdir_leaves_the_current_drive)
{
    fresh();
    uint8_t was = std_cur;
    ASSERT_TRUE(rows_chdir("B:gone") < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_ENOENT));
    ASSERT_EQ(std_cur, was);
}

UTEST(rows, a_rename_across_drives_is_enodev)
{
    fresh();
    ASSERT_TRUE(rows_rename("A:/x", "B:/y") < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_ENODEV));
    ASSERT_TRUE(rows_rename("x", "B:/y") < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_ENODEV));
    ASSERT_TRUE(rows_rename("B:/y", "x") < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_ENODEV));
    ASSERT_EQ(fake_a.renames + fake_b.renames, 0);
    ASSERT_EQ(rows_rename("x", "A:/y"), 0);
    ASSERT_EQ(fake_a.renames, 1);
    ASSERT_EQ(fake_b.renames, 0);
}

UTEST(rows, an_unclaimed_drive_name_is_enodev)
{
    fresh();
    ASSERT_TRUE(ssys_open("Z:x", O_RD) < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_ENODEV));
    ASSERT_TRUE(rows_stat("Z:x") < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_ENODEV));
    ASSERT_TRUE(rows_chdir("Z:") < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_ENODEV));
    /* A device is no drive either. */
    ASSERT_TRUE(rows_stat("CON:") < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_ENODEV));
    ASSERT_EQ(fake_a.stats + fake_b.stats, 0);
}

UTEST(rows, a_free_descriptor_is_ebadf)
{
    fresh();
    char name[16];
    ASSERT_TRUE(rows_readdir(3, name, sizeof name) < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_EBADF));
    ASSERT_TRUE(rows_readdir(DIR_MAX_OPEN, name, sizeof name) < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_EBADF));
    int des = rows_opendir("d");
    ASSERT_TRUE(des >= 0);
    ASSERT_EQ(rows_closedir(des), 0);
    ASSERT_TRUE(rows_readdir(des, name, sizeof name) < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_EBADF));
    ASSERT_TRUE(rows_closedir(des) < 0);
    ASSERT_EQ(ssys_errno(), rows_errno(API_EBADF));
    ASSERT_EQ(fake_a.reads + fake_b.reads, 0);
}

UTEST(rows, a_directory_reads_from_the_drive_it_opened_on)
{
    fresh();
    int da = rows_opendir("d");
    int db = rows_opendir("B:/d");
    ASSERT_TRUE(da >= 0 && db >= 0 && da != db);
    ASSERT_EQ(rows_chdir("B:"), 0);
    char name[16];
    ASSERT_EQ(rows_readdir(da, name, sizeof name), 0);
    ASSERT_STREQ(name, "e0");
    ASSERT_EQ(fake_a.reads, 1);
    ASSERT_EQ(fake_b.reads, 0);
    ASSERT_EQ(rows_readdir(db, name, sizeof name), 0);
    ASSERT_EQ(fake_b.reads, 1);
    dir_stop();
    ASSERT_FALSE(fake_a.open[da]);
    ASSERT_FALSE(fake_b.open[db]);
}

UTEST(rows, the_dir_savestate_carries_the_current_drive)
{
    fresh();
    ASSERT_EQ(rows_chdir("B:/sub"), 0);
    int da = rows_opendir("A:/d");
    ASSERT_TRUE(da >= 0);
    char name[16];
    ASSERT_EQ(rows_readdir(da, name, sizeof name), 0);

    static uint8_t blob[8192];
    ASSERT_TRUE(dir_sst.size <= sizeof blob);
    sst_cursor_t c = {.at = blob, .end = blob + dir_sst.size};
    dir_sst.save(&c, 0);
    ASSERT_TRUE(sst_ok(&c));

    ASSERT_EQ(rows_chdir("A:/elsewhere"), 0);
    ASSERT_EQ(rows_closedir(da), 0);
    ASSERT_TRUE(std_drive_at(std_cur) == &rows_a_drive);

    c = (sst_cursor_t){.at = blob, .end = blob + dir_sst.size};
    ASSERT_TRUE(dir_sst.load(&c, 0));
    ASSERT_TRUE(std_drive_at(std_cur) == &rows_b_drive);
    char cwd[64];
    rows_getcwd(cwd, sizeof cwd);
    ASSERT_STREQ(cwd, "B:/sub");
    /* The directory is open on A: again, wound past the entry read. */
    ASSERT_TRUE(fake_a.open[da]);
    ASSERT_FALSE(fake_b.open[da]);
    ASSERT_EQ(rows_readdir(da, name, sizeof name), 0);
    ASSERT_STREQ(name, "e1");
    dir_stop();
}

/* The current drive's folder that getcwd cannot give is left out, and the
 * load makes the boot drive current, not the drive whose folder came
 * before it in the state. */
UTEST(rows, a_current_folder_getcwd_cannot_give_leaves_the_boot_drive)
{
    fresh();
    ASSERT_EQ(rows_chdir("B:/sub"), 0);
    ASSERT_EQ(rows_chdir("A:/x"), 0);
    fake_a.lost = true;

    static uint8_t blob[8192];
    sst_cursor_t c = {.at = blob, .end = blob + dir_sst.size};
    dir_sst.save(&c, 0);
    ASSERT_TRUE(sst_ok(&c));
    fake_a.lost = false;

    ASSERT_EQ(rows_chdir("B:"), 0);
    c = (sst_cursor_t){.at = blob, .end = blob + dir_sst.size};
    ASSERT_TRUE(dir_sst.load(&c, 0));
    ASSERT_TRUE(std_drive_at(std_cur) == &rows_a_drive);
    char cwd[64];
    rows_getcwd(cwd, sizeof cwd);
    ASSERT_STREQ(cwd, "A:/x");
    ASSERT_STREQ(fake_b.cwd, "/sub");
    dir_stop();
}

UTEST_MAIN()
