/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* SAVE:, the FatFs volume in the running program's .sav (osal/fat/save.h),
 * on a machine that boots a ROM copied into a folder of its own: the .sav is
 * beside it, made by the first write and not before, and SAVE: is there only
 * while the program runs. The machine is the host's build, so this runs on
 * the desktop emulators, where FS: or the letters are the boot drive, and in
 * the libretro core, where SAVE: is the only drive. */

#include "core/api/arg.h"
#include "core/api/dir.h"
#include "core/api/proc.h"
#include "core/api/std.h"
#include "core/str/str.h"
#include "core/sys/sst.h"
#include "osal/dir.h"
#include "osal/fat/save.h"
#include "emu_boot.h"
#include "dirsys.h"
#include "stdsys.h"
#include "tb_hostos.h"
#include "machine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#define O_RD 0x01
#define O_WR 0x02
#define O_CREAT_ 0x10
#define O_TRUNC_ 0x20

static char g_dir[TEST_PATH_MAX]; /* the ROM's folder, a host path */

static void host_join(char *out, size_t sz, const char *name)
{
    snprintf(out, sz, "%s/%s", g_dir, name);
}

static bool host_copy(const char *from, const char *to)
{
    FILE *in = fopen(from, "rb"), *out = in ? fopen(to, "wb") : NULL;
    bool ok = in && out;
    char buf[4096];
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0)
        ok = fwrite(buf, 1, n, out) == n;
    if (in)
        fclose(in);
    if (out)
        ok = fclose(out) == 0 && ok;
    return ok;
}

static long host_size(const char *name)
{
    char path[TEST_PATH_MAX];
    host_join(path, sizeof path, name);
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}

/* The host boots a ROM by its host path. */
static bool boot(void)
{
    char rom[TEST_PATH_MAX];
    host_join(rom, sizeof rom, "Game.RP6502");
    return emu_restart(rom);
}

static bool on_save(void)
{
    return std_drive_at(std_cur)->portable;
}

/* A new folder holding Game.RP6502, booted, so SAVE: is Game.sav there.
 * The host's own drive, where there is one, is in that folder too. */
static bool fresh(void)
{
    if (!host_make_tmpdir(g_dir, sizeof g_dir))
        return false;
    char rom[TEST_PATH_MAX];
    host_join(rom, sizeof rom, "Game.RP6502");
    if (!host_copy(TEST_FIXTURE, rom))
        return false;
    api_set_errno_opt(2);
    if (!boot())
        return false;
    api_errno err;
    return on_save() || dir_chdir(g_dir, &err);
}

static void stop(void)
{
    sys_stop();
    sys_commit();
}

static int16_t call_path(bool (*op)(void), const char *path)
{
    dsys_path(path);
    op();
    return dsys_ax();
}

static void cwd(char *buf, size_t sz)
{
    xstack_ptr = XSTACK_SIZE;
    dir_api_getcwd();
    if (dsys_ax() >= 0)
        dsys_str(buf, sz);
    else
        buf[0] = 0;
}

/* Until a program writes to it, SAVE: reads as an empty volume, freshly
 * formatted, and no .sav exists, even after the program stops. */
UTEST(save, a_program_that_never_writes_leaves_nothing)
{
    ASSERT_TRUE(fresh());
    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/"), 0);
    ASSERT_TRUE(on_save());

    ASSERT_EQ(call_path(dir_api_opendir, "SAVE:/"), 0);
    dsys_des(0);
    dir_api_readdir();
    ASSERT_EQ(dsys_ax(), 0);
    f_stat_t info;
    dsys_filinfo(&info);
    ASSERT_EQ(info.fname[0], 0);
    dsys_des(0);
    dir_api_closedir();

    ASSERT_EQ(call_path(dir_api_stat, "SAVE:/x"), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_ENOENT));
    ASSERT_TRUE(ssys_open("x", O_RD) < 0);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_ENOENT));

    ASSERT_EQ(call_path(dir_api_getfree, "SAVE:"), 0);
    uint32_t fre, tot;
    dsys_getfree(&fre, &tot);
    ASSERT_EQ(fre, tot);
    ASSERT_TRUE(tot > 120000); /* 64 MB, less the FATs and the root */

    stop();
    ASSERT_EQ(host_size("Game.sav"), -1);
}

/* Folders work as on any drive, an unqualified path is on the current one,
 * and ".." at the root stays there. */
UTEST(save, folders_and_the_working_directory)
{
    ASSERT_TRUE(fresh());
    char here[API_PATH_MAX + 1], was[API_PATH_MAX + 1];
    cwd(was, sizeof was);
    /* A working directory on a UNC share has no drive name to go back to. */
    bool has_own = !on_save() && strchr(was, ':');

    ASSERT_EQ(call_path(dir_api_mkdir, "SAVE:/a"), 0);
    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/a"), 0);
    cwd(here, sizeof here);
    ASSERT_STREQ(here, "SAVE:/a");

    int f = ssys_open("x", O_WR | O_CREAT_ | O_TRUNC_);
    ASSERT_TRUE(f >= 0);
    ASSERT_EQ(ssys_write(f, "hi", 2), 2);
    ASSERT_EQ(ssys_close(f), 0);
    ASSERT_EQ(call_path(dir_api_stat, "SAVE:/a/x"), 0);
    f_stat_t info;
    dsys_filinfo(&info);
    ASSERT_EQ(info.fsize, 2u);
    ASSERT_STREQ(info.fname, "x");

    ASSERT_EQ(call_path(dir_api_chdir, ".."), 0);
    cwd(here, sizeof here);
    ASSERT_STREQ(here, "SAVE:/");
    ASSERT_EQ(call_path(dir_api_chdir, ".."), 0);
    cwd(here, sizeof here);
    ASSERT_STREQ(here, "SAVE:/");
    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:a"), 0);

    /* The host's own drive by its bare name is its folder as it was. */
    if (has_own)
    {
        char bare[API_PATH_MAX + 1];
        snprintf(bare, sizeof bare, "%.*s", (int)(strchr(was, ':') - was + 1), was);
        ASSERT_EQ(call_path(dir_api_chdir, bare), 0);
        cwd(here, sizeof here);
        ASSERT_STREQ(here, was);
        ASSERT_FALSE(on_save());
        ASSERT_EQ(call_path(dir_api_chdir, "SAVE:"), 0);
        cwd(here, sizeof here);
        ASSERT_STREQ(here, "SAVE:/a");
    }
}

/* The .sav holds what was written, from its first write, and the next run of
 * the program finds it there, with SAVE:'s folder at the root again. */
UTEST(save, the_sav_grows_and_outlasts_the_program)
{
    ASSERT_TRUE(fresh());
    ASSERT_EQ(call_path(dir_api_mkdir, "SAVE:/hi"), 0);
    long first = host_size("Game.sav");
    ASSERT_TRUE(first > 0);
    ASSERT_EQ(first % 512, 0);

    int f = ssys_open("SAVE:/hi/score.dat", O_WR | O_CREAT_);
    ASSERT_TRUE(f >= 0);
    char chunk[256];
    memset(chunk, 'z', sizeof chunk);
    for (int i = 0; i < 32; i++) /* 8 KB, two clusters */
        ASSERT_EQ(ssys_write(f, chunk, sizeof chunk), (int)sizeof chunk);
    ASSERT_EQ(ssys_close(f), 0);
    ASSERT_TRUE(host_size("Game.sav") > first);

    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/hi"), 0);
    ASSERT_TRUE(boot());
    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:"), 0);
    char here[API_PATH_MAX + 1];
    cwd(here, sizeof here);
    ASSERT_STREQ(here, "SAVE:/");
    f = ssys_open("SAVE:/hi/score.dat", O_RD);
    ASSERT_TRUE(f >= 0);
    char buf[4] = {0};
    ASSERT_EQ(ssys_read(f, buf, 3), 3);
    ASSERT_STREQ(buf, "zzz");
    ssys_close(f);
}

/* SAVE: goes when the program stops. What it left open is written and
 * closed, and SAVE: is then a drive the machine does not have. */
UTEST(save, save_is_gone_once_the_program_stops)
{
    ASSERT_TRUE(fresh());
    int f = ssys_open("SAVE:/left.txt", O_WR | O_CREAT_);
    ASSERT_TRUE(f >= 0);
    ASSERT_EQ(ssys_write(f, "open", 4), 4);
    stop();

    ASSERT_TRUE(ssys_write(f, "x", 1) < 0);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_EBADF));
    ASSERT_EQ(call_path(dir_api_stat, "SAVE:/left.txt"), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_ENODEV));
    ASSERT_TRUE(ssys_open("SAVE:/left.txt", O_RD) < 0);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_ENODEV));
    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/"), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_ENODEV));

    ASSERT_TRUE(boot());
    f = ssys_open("SAVE:/left.txt", O_RD);
    ASSERT_TRUE(f >= 0);
    char buf[5] = {0};
    ASSERT_EQ(ssys_read(f, buf, 4), 4);
    ASSERT_STREQ(buf, "open");
    ssys_close(f);
}

/* An exec as the 6502 asks for one: the program stops, and the load comes
 * after, with the drives as the program left them. */
static void exec(const char *path)
{
    arg_clear();
    arg_append(path);
    proc_exec_request();
    sys_commit();
    proc_exec_task();
    sys_commit();
}

/* No program runs from SAVE:. An exec with a SAVE: file open is refused
 * with EBUSY, as before, and one whose path routes to SAVE: fails to boot,
 * a relative one too while the working directory is there, even when the
 * host's own drive has a ROM by that name. */
UTEST(save, no_program_runs_from_save)
{
    ASSERT_TRUE(fresh());
    char rom[TEST_PATH_MAX];
    host_join(rom, sizeof rom, "next.rp6502");
    ASSERT_TRUE(host_copy(TEST_FIXTURE, rom));
    char was[API_PATH_MAX + 1];
    cwd(was, sizeof was);
    /* A working directory on a UNC share has no drive name to go back to. */
    bool has_own = !on_save() && strchr(was, ':');

    int f = ssys_open("SAVE:/next.rp6502", O_WR | O_CREAT_);
    ASSERT_TRUE(f >= 0);
    ASSERT_TRUE(std_exec_refused());
#if defined(RP6502_HAS_EXEC) && !RP6502_HAS_EXEC
    /* A game player has no exec at all. */
    xstack_ptr = XSTACK_SIZE;
    proc_api_exec();
    ASSERT_EQ(dsys_ax(), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_ENOSYS));
#endif
    ASSERT_EQ(ssys_close(f), 0);
    ASSERT_FALSE(std_exec_refused());

    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/"), 0);
    exec("next.rp6502");
    ASSERT_STREQ(proc_boot_error(), S(STR_ERR_ROM_NAME_INVALID));
    ASSERT_FALSE(sys_active());

    ASSERT_TRUE(boot());
    exec("SAVE:/next.rp6502");
    ASSERT_STREQ(proc_boot_error(), S(STR_ERR_ROM_NAME_INVALID));

    /* From the host's own folder, the same name boots. */
    if (has_own)
    {
        ASSERT_TRUE(boot());
        char bare[API_PATH_MAX + 1];
        snprintf(bare, sizeof bare, "%.*s", (int)(strchr(was, ':') - was + 1), was);
        ASSERT_EQ(call_path(dir_api_chdir, bare), 0);
        exec("next.rp6502");
        ASSERT_STREQ(proc_boot_error(), "");
        ASSERT_TRUE(sys_running());
    }
}

/* A ROM installed as a ":name" has its .sav beside the file it was
 * installed from, named after that file and not after the ":name". */
UTEST(save, an_installed_rom_saves_beside_its_file)
{
    ASSERT_TRUE(host_make_tmpdir(g_dir, sizeof g_dir));
#ifdef _WIN32
    static const char file[] = "Real Game.rp6502", sav[] = "Real Game.sav";
#else
    static const char file[] = "Spiel \xC3\xBC \xE6\xB8\xB8.rp6502",
                      sav[] = "Spiel \xC3\xBC \xE6\xB8\xB8.sav";
#endif
    char rom[TEST_PATH_MAX];
    host_join(rom, sizeof rom, file);
    ASSERT_TRUE(host_copy(TEST_FIXTURE, rom));
    ASSERT_TRUE(rom_alias_insert_as(rom, "other.rp6502") != NULL);
    api_set_errno_opt(2);
    ASSERT_TRUE(emu_restart(":other.rp6502"));
    int f = ssys_open("SAVE:/s.txt", O_WR | O_CREAT_);
    ASSERT_TRUE(f >= 0);
    ASSERT_EQ(ssys_write(f, "one", 3), 3);
    ASSERT_EQ(ssys_close(f), 0);
    stop();
    rom_alias_remove(":other.rp6502");
    ASSERT_TRUE(host_size(sav) > 0);
    ASSERT_EQ(host_size("other.sav"), -1);
}

/* Another program holding the .sav, as a second emulator would, makes
 * SAVE: fail with EIO, and the .sav is left as it was. */
UTEST(save, a_sav_held_elsewhere_is_left_alone)
{
    ASSERT_TRUE(fresh());
    int f = ssys_open("SAVE:/s.txt", O_WR | O_CREAT_);
    ASSERT_TRUE(f >= 0);
    ASSERT_EQ(ssys_write(f, "one", 3), 3);
    ASSERT_EQ(ssys_close(f), 0);
    stop();
    long size = host_size("Game.sav");
    ASSERT_TRUE(size > 0);

    char path[TEST_PATH_MAX];
    host_join(path, sizeof path, "Game.sav");
#ifdef _WIN32
    FILE *held = fopen(path, "r+b"); /* shares writing, which the .sav refuses */
    ASSERT_TRUE(held != NULL);
#else
    int held = open(path, O_RDWR);
    ASSERT_TRUE(held >= 0);
    ASSERT_EQ(flock(held, LOCK_EX | LOCK_NB), 0);
#endif
    ASSERT_TRUE(boot());
    ASSERT_TRUE(ssys_open("SAVE:/s.txt", O_RD) < 0);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_EIO));
    ASSERT_TRUE(ssys_open("SAVE:/t.txt", O_WR | O_CREAT_) < 0);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_EIO));
#ifdef _WIN32
    fclose(held);
#else
    close(held);
#endif
    ASSERT_EQ(host_size("Game.sav"), size);

    /* Once it is let go, the same program reads it. */
    f = ssys_open("SAVE:/s.txt", O_RD);
    ASSERT_TRUE(f >= 0);
    char buf[4] = {0};
    ASSERT_EQ(ssys_read(f, buf, 3), 3);
    ASSERT_STREQ(buf, "one");
    ssys_close(f);
}

static uint8_t *g_state;

static bool take_state(unsigned flags)
{
    free(g_state);
    g_state = malloc(sst_size());
    return g_state && !sst_save(g_state, sst_size(), flags);
}

/* A savestate carries the working directory of every drive, SAVE:'s even
 * for netplay (SST_SHARED), and reopens a SAVE: file by its path; what the
 * .sav holds is not in the state. */
UTEST(save, a_savestate_keeps_saves_folder_and_files)
{
    static const unsigned flags[] = {0, SST_SHARED};
    for (size_t i = 0; i < sizeof flags / sizeof *flags; i++)
    {
        ASSERT_TRUE(fresh());
        ASSERT_EQ(call_path(dir_api_mkdir, "SAVE:/a"), 0);
        int f = ssys_open("SAVE:/a/x", O_WR | O_CREAT_);
        ASSERT_TRUE(f >= 0);
        ASSERT_EQ(ssys_write(f, "abcdef", 6), 6);
        ASSERT_EQ(ssys_close(f), 0);
        ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/a"), 0);
        f = ssys_open("x", O_RD);
        ASSERT_TRUE(f >= 0);
        char buf[4] = {0};
        ASSERT_EQ(ssys_read(f, buf, 2), 2);
        /* A directory open on SAVE: is carried too, at its count. */
        ASSERT_EQ(call_path(dir_api_opendir, "SAVE:/a"), 0);
        f_stat_t info;
        dsys_des(0);
        dir_api_readdir();
        ASSERT_EQ(dsys_ax(), 0);

        ASSERT_TRUE(take_state(flags[i]));
        ASSERT_EQ(ssys_close(f), 0);
        dsys_des(0);
        dir_api_closedir();
        ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/"), 0);
        ASSERT_TRUE(sst_load(g_state, sst_size(), flags[i]) == NULL);

        char here[API_PATH_MAX + 1];
        cwd(here, sizeof here);
        ASSERT_STREQ(here, "SAVE:/a");
        ASSERT_EQ(ssys_read(f, buf, 2), 2);
        ASSERT_STREQ(buf, "cd");
        ssys_close(f);
        dsys_des(0);
        dir_api_readdir();
        ASSERT_EQ(dsys_ax(), 0);
        dsys_filinfo(&info);
        ASSERT_EQ(info.fname[0], 0); /* x was the one entry, read before */
        dsys_des(0);
        dir_api_closedir();
        ASSERT_EQ(dsys_ax(), 0);
    }
    free(g_state);
    g_state = NULL;
}

UTEST_MAIN_EMU()
