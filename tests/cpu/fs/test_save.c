/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* SAVE:, the FatFs volume in the running program's .sav (osal/fat/save.h),
 * on a machine that boots a ROM copied into a folder of its own: the .sav is
 * beside it, made by the program's first write to SAVE: and not before, and
 * SAVE: is there only while the program runs. A .sav that is there and
 * cannot be the volume stops the program's launch, with the reason on the
 * console. The machine is the host's build, so this runs on the desktop
 * emulators, where FS: or the letters are the boot drive, and in the
 * libretro core, where SAVE: is the only drive, and a launch with no .sav
 * checks that one could be made. */

#include "core/api/arg.h"
#include "core/api/dir.h"
#include "core/api/proc.h"
#include "core/api/std.h"
#include "core/rom/nodrive.h"
#include "core/str/str.h"
#include "core/sys/sst.h"
#include "osal/dir.h"
#include "osal/fat/save.h"
#include "osal/fs.h"
#include "emu_boot.h"
#include "dirsys.h"
#include "stdsys.h"
#include "tb_hostos.h"
#include "tb_seed.h"
#include "machine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <sys/stat.h>
#define mkdir(path, mode) _mkdir(path)
#define rmdir _rmdir
#define chmod _chmod
#define unlink _unlink
#define S_READ_ONLY _S_IREAD
#define S_WRITABLE (_S_IREAD | _S_IWRITE)
#define getcwd _getcwd
#define chdir _chdir
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#define S_READ_ONLY 0444
#define S_WRITABLE 0644
#endif

#define O_RD 0x01
#define O_WR 0x02
#define O_CREAT_ 0x10
#define O_TRUNC_ 0x20

static char g_dir[TEST_PATH_MAX]; /* the ROM's folder, a host path */

/* A path too long for out is no path, which no host call finds. */
static void host_join(char *out, size_t sz, const char *name)
{
    if (snprintf(out, sz, "%s/%s", g_dir, name) >= (int)sz)
        out[0] = 0;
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
    tb_set_save_file(NULL);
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

/* A program that never writes to SAVE: leaves no .sav, though it may look:
 * until the first write SAVE: is an empty volume, freshly formatted. The
 * first write makes the .sav. */
UTEST(save, the_first_write_makes_the_sav)
{
    ASSERT_TRUE(fresh());
    stop();
    ASSERT_EQ(host_size("Game.sav"), -1);

    ASSERT_TRUE(boot());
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
    ASSERT_TRUE(ssys_open("SAVE:/x", O_RD) < 0);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_ENOENT));
    ASSERT_EQ(call_path(dir_api_getfree, "SAVE:"), 0);
    uint32_t fre, tot;
    dsys_getfree(&fre, &tot);
    ASSERT_EQ(fre, tot);
    ASSERT_TRUE(tot > 120000); /* 64 MB, less the FATs and the root */
    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/"), 0);
    char here[API_PATH_MAX + 1];
    cwd(here, sizeof here);
    ASSERT_STREQ(here, "SAVE:/");
    ASSERT_EQ(host_size("Game.sav"), -1);

    ASSERT_EQ(call_path(dir_api_mkdir, "SAVE:/a"), 0);
    ASSERT_TRUE(host_size("Game.sav") > 0);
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

/* The .sav holds what was written, from its first use, and the next run of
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

#if RP6502_HAS_EXEC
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
#endif

/* An EXEC as the 6502 makes it, with path alone in its argv. */
static int16_t api_exec(const char *path)
{
    size_t n = strlen(path) + 1;
    xstack_ptr = (uint16_t)(XSTACK_SIZE - 4 - n);
    uint8_t *data = &xstack[xstack_ptr];
    data[0] = 4, data[1] = 0, data[2] = 0, data[3] = 0;
    memcpy(data + 4, path, n);
    proc_api_exec();
    return dsys_ax();
}

/* No program runs from SAVE:. An exec with a SAVE: file open is refused
 * with EBUSY, which comes first, and one whose path is on SAVE: with
 * EACCES. So is any exec while SAVE: is the current drive, even of the
 * absolute path of a ROM on the host's own drive. The program that asked
 * keeps running with its arguments. A game player has no exec at all:
 * ENOSYS. */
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
#if RP6502_HAS_EXEC
    const api_errno busy = API_EBUSY, refused = API_EACCES;
#else
    const api_errno busy = API_ENOSYS, refused = API_ENOSYS;
#endif

    int f = ssys_open("SAVE:/next.rp6502", O_WR | O_CREAT_);
    ASSERT_TRUE(f >= 0);
    ASSERT_TRUE(std_exec_refused());
    ASSERT_EQ(api_exec("SAVE:/next.rp6502"), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(busy));
    ASSERT_TRUE(sys_running());
    ASSERT_EQ(ssys_close(f), 0);
    ASSERT_FALSE(std_exec_refused());

    char argv0[API_PATH_MAX + 1];
    snprintf(argv0, sizeof argv0, "%s", arg_index(0));
    ASSERT_EQ(api_exec("SAVE:/next.rp6502"), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(refused));
    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/"), 0);
    ASSERT_EQ(api_exec("next.rp6502"), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(refused));
    if (has_own)
    {
        char own[API_PATH_MAX + 1];
        snprintf(own, sizeof own, "%s%s%s", was,
                 was[strlen(was) - 1] == '/' ? "" : "/", "next.rp6502");
        ASSERT_EQ(api_exec(own), -1);
        ASSERT_EQ(ssys_errno(), api_platform_errno(refused));
    }
    ASSERT_TRUE(sys_running());
    ASSERT_STREQ(arg_index(0), argv0);
    ASSERT_EQ(arg_index(1), NULL);

#if RP6502_HAS_EXEC
    ASSERT_FALSE(proc_exec_inflight());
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
#else
    (void)has_own;
#endif
}

/* The host's ROM on no drive (core/rom/nodrive.h), from the file name in
 * g_dir, a copy of the fixture, booted by its ":name". */
static bool boot_nodrive(const char *name)
{
    char rom[TEST_PATH_MAX];
    host_join(rom, sizeof rom, name);
    char *abs = host_copy(TEST_FIXTURE, rom) ? fs_host_realpath(rom) : NULL;
    const char *argv0 = abs ? nodrive_set(rom, abs) : NULL;
    free(abs);
    return argv0 && emu_restart(argv0);
}

/* The host's ROM on no drive has its .sav beside its host file, named after
 * that file, whose name the code page may not hold. */
UTEST(save, the_hosts_rom_on_no_drive_saves_beside_its_file)
{
    tb_set_save_file(NULL);
    ASSERT_TRUE(host_make_tmpdir(g_dir, sizeof g_dir));
#ifdef _WIN32
    static const char file[] = "Real Game.rp6502", sav[] = "Real Game.sav";
#else
    static const char file[] = "Spiel \xC3\xBC \xE6\xB8\xB8.rp6502",
                      sav[] = "Spiel \xC3\xBC \xE6\xB8\xB8.sav";
#endif
    api_set_errno_opt(2);
    ASSERT_TRUE(boot_nodrive(file));
    ASSERT_EQ(arg_index(0)[0], ':');
    int f = ssys_open("SAVE:/s.txt", O_WR | O_CREAT_);
    ASSERT_TRUE(f >= 0);
    ASSERT_EQ(ssys_write(f, "one", 3), 3);
    ASSERT_EQ(ssys_close(f), 0);
    stop();
    nodrive_clear();
    ASSERT_TRUE(host_size(sav) > 0);
}

/* Game.sav with a file on it, then the program stopped. */
static bool saved(char *path, size_t sz)
{
    if (!fresh())
        return false;
    int f = ssys_open("SAVE:/s.txt", O_WR | O_CREAT_);
    bool ok = f >= 0 && ssys_write(f, "one", 3) == 3 && ssys_close(f) == 0;
    stop();
    host_join(path, sz, "Game.sav");
    return ok;
}

/* A boot that the .sav stops: the program does not run, the console's line
 * says why, and the .sav is as it was. */
static bool refused(const char *why, long size)
{
    return !boot() && strcmp(proc_boot_error(), why) == 0 && !sys_active() &&
           host_size("Game.sav") == size;
}

/* Another program holding the .sav, as a second emulator would, stops the
 * start, and once it is let go the program runs on it. */
UTEST(save, a_sav_held_elsewhere_stops_the_start)
{
    char path[TEST_PATH_MAX];
    ASSERT_TRUE(saved(path, sizeof path));
    long size = host_size("Game.sav");
#ifdef _WIN32
    FILE *held = fopen(path, "r+b"); /* shares writing, which the .sav refuses */
    ASSERT_TRUE(held != NULL);
#else
    int held = open(path, O_RDWR);
    ASSERT_TRUE(held >= 0);
    ASSERT_EQ(flock(held, LOCK_EX | LOCK_NB), 0);
#endif
    ASSERT_TRUE(refused("?Save file in use by another emulator\n", size));
#ifdef _WIN32
    fclose(held);
#else
    close(held);
#endif
    ASSERT_TRUE(boot());
    int f = ssys_open("SAVE:/s.txt", O_RD);
    ASSERT_TRUE(f >= 0);
    char buf[4] = {0};
    ASSERT_EQ(ssys_read(f, buf, 3), 3);
    ASSERT_STREQ(buf, "one");
    ssys_close(f);
}

/* A break in the pass of a start stops a program that never ran, and
 * SAVE: goes with it, letting go of the .sav. */
UTEST(save, a_break_before_the_start_leaves_no_save)
{
    char path[TEST_PATH_MAX];
    ASSERT_TRUE(saved(path, sizeof path));
    char rom[TEST_PATH_MAX];
    host_join(rom, sizeof rom, "Game.RP6502");
    ASSERT_TRUE(proc_boot(rom, 0, NULL, 0));
    proc_break();
    sys_commit();
    ASSERT_FALSE(sys_active());
    ASSERT_EQ(call_path(dir_api_stat, "SAVE:/s.txt"), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_ENODEV));
#ifdef _WIN32
    FILE *held = fopen(path, "r+b");
    ASSERT_TRUE(held != NULL);
    fclose(held);
#else
    int held = open(path, O_RDWR);
    ASSERT_TRUE(held >= 0);
    ASSERT_EQ(flock(held, LOCK_EX | LOCK_NB), 0);
    close(held);
#endif
}

/* A file of the .sav's name that holds no volume, an empty one too, stops
 * the start, and is never written. */
UTEST(save, a_sav_without_a_volume_stops_the_start)
{
    ASSERT_TRUE(fresh());
    stop();
    char path[TEST_PATH_MAX];
    host_join(path, sizeof path, "Game.sav");
    FILE *w = fopen(path, "wb");
    ASSERT_TRUE(w != NULL);
    ASSERT_TRUE(fputs("high score 1000\n", w) >= 0);
    fclose(w);
    ASSERT_TRUE(refused("?Save file invalid\n", 16));
    w = fopen(path, "wb");
    ASSERT_TRUE(w != NULL);
    fclose(w);
    ASSERT_TRUE(refused("?Save file invalid\n", 0));
}

/* A .sav that cannot be written stops the start. Root can write anything,
 * so it does not hold there. */
UTEST(save, a_sav_that_cannot_be_written_stops_the_start)
{
#ifndef _WIN32
    if (geteuid() == 0)
        UTEST_SKIP("root writes any file");
#endif
    char path[TEST_PATH_MAX];
    ASSERT_TRUE(saved(path, sizeof path));
    long size = host_size("Game.sav");
    ASSERT_EQ(chmod(path, S_READ_ONLY), 0);
    bool ok = refused("?Save file read-only\n", size);
    ASSERT_EQ(chmod(path, S_WRITABLE), 0);
    ASSERT_TRUE(ok);
}

/* A .sav the host fails to open for any other reason, here a folder of
 * that name, stops the start. */
UTEST(save, a_sav_that_cannot_be_opened_stops_the_start)
{
    ASSERT_TRUE(fresh());
    stop();
    char path[TEST_PATH_MAX];
    host_join(path, sizeof path, "Game.sav");
    ASSERT_EQ(mkdir(path, 0755), 0);
    bool ok = !boot() && strcmp(proc_boot_error(), "?Save file unreadable\n") == 0;
    ASSERT_EQ(rmdir(path), 0);
    ASSERT_TRUE(ok);
}

/* A .sav that cannot be made, here in a folder that is a file, fails the
 * program's first write with EIO, and the program goes on, reading SAVE: as
 * the empty volume it is. Where SAVE: is the only drive, the launch checks
 * the folder first, and refuses. */
UTEST(save, a_sav_that_cannot_be_made_fails_the_write)
{
    ASSERT_TRUE(fresh());
    stop();
    char plain[TEST_PATH_MAX], named[TEST_PATH_MAX];
    host_join(plain, sizeof plain, "plain");
    FILE *w = fopen(plain, "wb");
    ASSERT_TRUE(w != NULL);
    fclose(w);
    ASSERT_TRUE(snprintf(named, sizeof named, "%s/x.sav", plain) < (int)sizeof named);
    tb_set_save_file(named);
    bool booted = boot();
    char why[64];
    snprintf(why, sizeof why, "%s", proc_boot_error());
    if (std_only_portable())
    {
        tb_set_save_file(NULL);
        ASSERT_FALSE(booted);
        ASSERT_STREQ(why, "?Save file unreadable\n");
        return;
    }
    ASSERT_TRUE(booted);
    ASSERT_EQ(call_path(dir_api_opendir, "SAVE:/"), 0);
    dsys_des(0);
    dir_api_closedir();
    ASSERT_EQ(call_path(dir_api_mkdir, "SAVE:/d"), -1);
    ASSERT_EQ(ssys_errno(), api_platform_errno(API_EIO));
    ASSERT_TRUE(sys_running());
    stop();
    tb_set_save_file(NULL);
}

/* With no .sav, a machine whose only drive is SAVE: launches only where one
 * could be made: here a folder that refuses writing, below which the .sav
 * would be made with the folder it is in. Elsewhere nothing is checked
 * until the first write. Root can write anything, and Windows tells only by
 * making a file, so it does not hold there. */
UTEST(save, a_launch_with_no_sav_checks_the_folder_on_a_save_only_machine)
{
#ifdef _WIN32
    UTEST_SKIP("Windows tells whether a folder takes a file only by making one");
#else
    if (geteuid() == 0)
        UTEST_SKIP("root writes any folder");
    ASSERT_TRUE(fresh());
    stop();
    char ro[TEST_PATH_MAX], named[TEST_PATH_MAX];
    host_join(ro, sizeof ro, "ro");
    ASSERT_EQ(mkdir(ro, 0755), 0);
    ASSERT_TRUE(snprintf(named, sizeof named, "%s/new/x.sav", ro) < (int)sizeof named);
    tb_set_save_file(named);
    ASSERT_TRUE(boot());
    stop();
    ASSERT_EQ(chmod(ro, 0555), 0);
    bool booted = boot();
    char why[64];
    snprintf(why, sizeof why, "%s", proc_boot_error());
    stop();
    ASSERT_EQ(chmod(ro, 0755), 0);
    tb_set_save_file(NULL);
    if (std_only_portable())
    {
        ASSERT_FALSE(booted);
        ASSERT_STREQ(why, "?Save file read-only\n");
    }
    else
        ASSERT_TRUE(booted);
    ASSERT_EQ(host_size("ro/new/x.sav"), -1);
#endif
}

/* A relative .sav path is against the host's working directory, as the
 * create takes it, and a folder in it that is not there yet is made with
 * the .sav, so a launch takes it, where it is checked too. */
UTEST(save, a_relative_sav_in_a_folder_still_to_make_launches)
{
    ASSERT_TRUE(fresh());
    stop();
    char was[TEST_PATH_MAX];
    ASSERT_TRUE(getcwd(was, sizeof was) != NULL);
    ASSERT_EQ(chdir(g_dir), 0);
    tb_set_save_file("new/x.sav");
    bool booted = boot();
    int f = booted ? ssys_open("SAVE:/s.txt", O_WR | O_CREAT_) : -1;
    bool closed = f >= 0 && ssys_close(f) == 0;
    stop();
    tb_set_save_file(NULL);
    ASSERT_EQ(chdir(was), 0);
    ASSERT_TRUE(booted);
    ASSERT_TRUE(closed);
    ASSERT_TRUE(host_size("new/x.sav") > 0);
}

#if RP6502_HAS_EXEC
/* An exec of a ROM whose .sav cannot be the volume fails as one of a ROM
 * that cannot load does: the program that asked has stopped, and the
 * reason is on the console. */
UTEST(save, an_exec_into_a_bad_sav_fails_as_a_bad_rom)
{
    ASSERT_TRUE(fresh());
    if (on_save())
        UTEST_SKIP("SAVE: is the only drive");
    char rom[TEST_PATH_MAX], sav[TEST_PATH_MAX];
    host_join(rom, sizeof rom, "next.rp6502");
    ASSERT_TRUE(host_copy(TEST_FIXTURE, rom));
    host_join(sav, sizeof sav, "next.sav");
    FILE *w = fopen(sav, "wb");
    ASSERT_TRUE(w != NULL);
    fclose(w);
    exec(rom);
    ASSERT_STREQ(proc_boot_error(), "?Save file invalid\n");
    ASSERT_FALSE(sys_active());
}
#endif

/* The host can name the .sav itself, as --save-file does: every program
 * then has that one, and none beside its ROM. */
UTEST(save, a_sav_the_host_names_is_the_one)
{
    ASSERT_TRUE(fresh());
    stop();
    char named[TEST_PATH_MAX];
    host_join(named, sizeof named, "named.sav");
    tb_set_save_file(named);
    ASSERT_TRUE(boot());
    int f = ssys_open("SAVE:/s.txt", O_WR | O_CREAT_);
    ASSERT_TRUE(f >= 0);
    ASSERT_EQ(ssys_close(f), 0);
    stop();
    tb_set_save_file(NULL);
    ASSERT_TRUE(host_size("named.sav") > 0);
    ASSERT_EQ(host_size("Game.sav"), -1);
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

/* A load that fails after the working directories are back, here at a
 * folder of the host's own drive that is gone, leaves no program, and so
 * the boot drive current, as the end of a chain does, and not SAVE:, which
 * the load made current before it failed. */
UTEST(save, a_failed_load_leaves_the_boot_drive_current)
{
    ASSERT_TRUE(fresh());
    if (on_save())
        UTEST_SKIP("SAVE: is the only drive");
    char was[API_PATH_MAX + 1];
    cwd(was, sizeof was);
    if (!strchr(was, ':'))
        UTEST_SKIP("a working directory on a UNC share has no drive name");
    char sub[TEST_PATH_MAX];
    host_join(sub, sizeof sub, "sub");
    ASSERT_EQ(mkdir(sub, 0755), 0);
    api_errno err;
    ASSERT_TRUE(dir_chdir(sub, &err));
    ASSERT_EQ(call_path(dir_api_mkdir, "SAVE:/a"), 0);
    ASSERT_EQ(call_path(dir_api_chdir, "SAVE:/a"), 0);
    char bare[API_PATH_MAX + 1];
    snprintf(bare, sizeof bare, "%.*s", (int)(strchr(was, ':') - was + 1), was);
    ASSERT_EQ(call_path(dir_api_chdir, bare), 0);
    ASSERT_FALSE(on_save());
    ASSERT_TRUE(take_state(0));

    ASSERT_TRUE(dir_chdir(g_dir, &err));
    ASSERT_EQ(rmdir(sub), 0);
    ASSERT_TRUE(sst_load(g_state, sst_size(), 0) != NULL);
    ASSERT_FALSE(on_save());
    free(g_state);
    g_state = NULL;
}

/* A load whose program's .sav cannot be mounted now, here one emptied
 * while another program ran, is refused with the reason a start gives. */
UTEST(save, a_savestate_refuses_a_sav_that_cannot_be_mounted)
{
    char path[TEST_PATH_MAX], other[TEST_PATH_MAX];
    ASSERT_TRUE(saved(path, sizeof path));
    ASSERT_TRUE(boot());
    ASSERT_TRUE(take_state(0));
    host_join(other, sizeof other, "Other.rp6502");
    ASSERT_TRUE(host_copy(TEST_FIXTURE, other));
    ASSERT_TRUE(emu_restart(other));
    FILE *w = fopen(path, "wb");
    ASSERT_TRUE(w != NULL);
    fclose(w);
    const char *why = sst_load(g_state, sst_size(), 0);
    ASSERT_TRUE(why != NULL);
    ASSERT_STREQ(why, "SAVE: save file invalid");
    free(g_state);
    g_state = NULL;
}

/* A load of the running program's own state keeps its SAVE:, and with no
 * .sav makes none. */
UTEST(save, a_savestate_load_makes_no_sav)
{
    ASSERT_TRUE(fresh());
    ASSERT_TRUE(take_state(0));
    ASSERT_TRUE(sst_load(g_state, sst_size(), 0) == NULL);
    ASSERT_TRUE(sst_load(g_state, sst_size(), SST_SHARED) == NULL);
    ASSERT_EQ(host_size("Game.sav"), -1);
    free(g_state);
    g_state = NULL;
}

/* A savestate names the host's ROM on no drive, and loads only where the
 * host has that one: here first after another ROM on no drive took its
 * place, then once it is back, in another case. */
UTEST(save, a_savestate_of_another_rom_on_no_drive_is_refused)
{
    tb_set_save_file(NULL);
    ASSERT_TRUE(host_make_tmpdir(g_dir, sizeof g_dir));
    api_set_errno_opt(2);
    ASSERT_TRUE(boot_nodrive("First.rp6502"));
    ASSERT_TRUE(take_state(0));
    ASSERT_TRUE(boot_nodrive("Second.rp6502"));
    const char *why = sst_load(g_state, sst_size(), 0);
    ASSERT_TRUE(why != NULL);
    ASSERT_STREQ(why, "NODR: a program from another ROM on no drive");
    ASSERT_TRUE(boot_nodrive("FIRST.RP6502"));
    ASSERT_TRUE(sst_load(g_state, sst_size(), 0) == NULL);
    ASSERT_STREQ(arg_index(0), ":First.rp6502");
    stop();
    nodrive_clear();
    free(g_state);
    g_state = NULL;
}

/* A savestate that names a ROM on no drive is refused where the host holds
 * none, since its program's argv[0] names a file this machine lacks. */
UTEST(save, a_savestate_of_a_rom_on_no_drive_is_refused_with_none)
{
    tb_set_save_file(NULL);
    ASSERT_TRUE(host_make_tmpdir(g_dir, sizeof g_dir));
    api_set_errno_opt(2);
    ASSERT_TRUE(boot_nodrive("Only.rp6502"));
    ASSERT_TRUE(take_state(0));
    stop();
    nodrive_clear();
    ASSERT_TRUE(fresh());
    const char *why = sst_load(g_state, sst_size(), 0);
    ASSERT_TRUE(why != NULL);
    ASSERT_STREQ(why, "NODR: a program from another ROM on no drive");
    free(g_state);
    g_state = NULL;
}

/* A savestate made with no ROM on no drive names none, and loads whatever
 * ROM on no drive the host holds, or none. */
UTEST(save, a_savestate_with_no_rom_on_no_drive_loads_with_any)
{
    ASSERT_TRUE(fresh());
    ASSERT_TRUE(take_state(0));
    ASSERT_TRUE(sst_load(g_state, sst_size(), 0) == NULL);
    char rom[TEST_PATH_MAX];
    host_join(rom, sizeof rom, "Other.rp6502");
    char *abs = host_copy(TEST_FIXTURE, rom) ? fs_host_realpath(rom) : NULL;
    ASSERT_TRUE(abs != NULL);
    ASSERT_TRUE(nodrive_set(rom, abs) != NULL);
    free(abs);
    ASSERT_TRUE(sst_load(g_state, sst_size(), 0) == NULL);
    stop();
    nodrive_clear();
    free(g_state);
    g_state = NULL;
}

UTEST_MAIN_EMU()
