/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* SAVE:'s block device, osal/fat/sav.c, under the FatFs drive of osal/fat,
 * on a backing in RAM. With no file, the volume reads as the template and
 * nothing is made until its first write, which makes the file, template
 * first; a file that is there is read as it is; and the file stays as short
 * as what is on it. A second volume, REF:, is a plain disk in RAM that
 * f_mkfs formats, to check the template that sav.py generates against what
 * FatFs itself writes. */

#include "osal/fat/fat.h"
#include "osal/fat/sav.h"
#include "osal/dir.h"
#include "osal/fs.h"
#include "fatfs/ff.h"
#include "fatfs/diskio.h"
#include "utest.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The backing: -1 bytes is no file. back_create_fails, back_write_fails and
 * back_read_fails make the next create, write or read fail as a host may. */
static uint8_t *back;
static int32_t back_size = -1;
static unsigned back_creates, back_writes;
static uint32_t back_first_write = 0xFFFFFFFF;
static bool back_create_fails, back_write_fails, back_read_fails;

sav_back_t sav_back_open(const char *path, bool create, uint32_t *size)
{
    (void)path;
    if (!create)
    {
        if (back_size < 0)
            return SAV_BACK_ABSENT;
        *size = (uint32_t)back_size;
        return SAV_BACK_OPEN;
    }
    back_creates++;
    if (back_size >= 0)
        return SAV_BACK_HELD;
    if (back_create_fails)
    {
        back_create_fails = false;
        return SAV_BACK_UNREADABLE;
    }
    back_size = 0;
    *size = 0;
    return SAV_BACK_OPEN;
}

sav_back_t sav_back_creatable(const char *path)
{
    (void)path;
    return SAV_BACK_ABSENT;
}

void sav_back_close(void)
{
}

void sav_back_remove(void)
{
    free(back);
    back = NULL;
    back_size = -1;
}

bool sav_back_read(uint32_t off, void *buf, uint32_t len)
{
    if (back_read_fails)
        return back_read_fails = false;
    if (back_size < 0 || off + len > (uint32_t)back_size)
        return false;
    memcpy(buf, back + off, len);
    return true;
}

bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    if (back_size < 0 || back_write_fails)
        return back_write_fails = false;
    if (!back_writes++)
        back_first_write = off;
    if (off + len > (uint32_t)back_size)
    {
        back = realloc(back, off + len);
        memset(back + back_size, 0, off + len - back_size);
        back_size = (int32_t)(off + len);
    }
    memcpy(back + off, buf, len);
    return true;
}

bool sav_back_sync(void) { return true; }

/* back_kept is what the host says of the syncs so far. */
static sav_kept_t back_kept = SAV_KEPT;
sav_kept_t sav_back_kept(void) { return back_kept; }

/* The last range dropped, as a host that keeps sectors apart forgets it. */
static uint32_t back_drop_off, back_drop_len;
void sav_back_drop(uint32_t off, uint32_t len)
{
    back_drop_off = off;
    back_drop_len = len;
}

bool sav_back_truncate(uint32_t size)
{
    if (back_size < 0 || size > (uint32_t)back_size)
        return false;
    back_size = (int32_t)size;
    return true;
}

/* REF:, every sector a pointer, NULL for one never written. */
static BYTE *ref[SAV_SECTORS];

DSTATUS disk_initialize(BYTE p) { return p > 1 ? STA_NOINIT : p ? 0 : sav_disk_initialize(); }
DSTATUS disk_status(BYTE p) { return p > 1 ? STA_NOINIT : p ? 0 : sav_disk_status(); }
DRESULT disk_read(BYTE p, BYTE *b, LBA_t s, UINT c)
{
    if (!p)
        return sav_disk_read(b, s, c);
    for (; c; c--, s++, b += 512)
        if (ref[s])
            memcpy(b, ref[s], 512);
        else
            memset(b, 0, 512);
    return RES_OK;
}
DRESULT disk_write(BYTE p, const BYTE *b, LBA_t s, UINT c)
{
    if (!p)
        return sav_disk_write(b, s, c);
    for (; c; c--, s++, b += 512)
    {
        if (!ref[s])
            ref[s] = malloc(512);
        memcpy(ref[s], b, 512);
    }
    return RES_OK;
}
DRESULT disk_ioctl(BYTE p, BYTE cmd, void *b)
{
    if (!p)
        return sav_disk_ioctl(cmd, b);
    switch (cmd)
    {
    case GET_SECTOR_COUNT:
        *(LBA_t *)b = SAV_SECTORS;
        return RES_OK;
    case CTRL_SYNC:
    case CTRL_TRIM:
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
static DWORD fattime;
DWORD get_fattime(void) { return fattime; }
int drive_mkfs_capture(BYTE t, DWORD a)
{
    (void)t, (void)a;
    return 0;
}
const char *VolumeStr[FF_VOLUMES] = {"SAVE", "REF"};

static FATFS fs;

/* SAVE: mounted, as save_mount mounts it, on a backing with no file: at
 * once, on the template. */
static FRESULT fresh(void)
{
    f_unmount("SAVE:");
    sav_disk_detach();
    free(back);
    back = NULL;
    back_size = -1;
    back_creates = back_writes = 0;
    back_first_write = 0xFFFFFFFF;
    back_create_fails = back_write_fails = back_read_fails = false;
    back_kept = SAV_KEPT;
    f_setcp(437);
    sav_disk_attach("test.sav", false, 0);
    return f_mount(&fs, "SAVE:", 1);
}

/* Mounted again on the file, as save_mount mounts a .sav that is there, so
 * a file without a volume fails the mount. */
static FRESULT remount(void)
{
    f_unmount("SAVE:");
    sav_disk_detach();
    sav_disk_attach("test.sav", true, (uint32_t)back_size);
    return f_mount(&fs, "SAVE:", 1);
}

/* The first sector of the data area, from the boot sector. */
static uint32_t data_lba(void)
{
    const uint8_t *b = sav_template[0].data;
    uint32_t rsv = b[14] | b[15] << 8;
    uint32_t fatsz = b[22] | b[23] << 8;
    uint32_t root = (uint32_t)(b[17] | b[18] << 8) * 32 / 512;
    return rsv + b[16] * fatsz + root;
}

static bool put(const char *path, const char *text)
{
    api_errno err;
    uint32_t n;
    int fd = fat_std_open(path, FS_WR | FS_CREAT | FS_TRUNC, &err);
    if (fd < 0)
        return false;
    bool ok = fat_std_write(fd, text, (uint32_t)strlen(text), &n, &err) == STD_OK &&
              n == strlen(text);
    return fat_std_close(fd, &err) == STD_OK && ok;
}

/* The text of path, up to size - 1 bytes, or "" when it does not open. */
static const char *get(const char *path, char *buf, uint32_t size)
{
    api_errno err;
    uint32_t got = 0;
    buf[0] = 0;
    int fd = fat_std_open(path, FS_RD, &err);
    if (fd < 0)
        return buf;
    if (fat_std_read(fd, buf, size - 1, &got, &err) != STD_OK)
        got = 0;
    buf[got] = 0;
    fat_std_close(fd, &err);
    return buf;
}

/* Writes n clusters to path and returns its first cluster. */
static DWORD put_clusters(const char *path, unsigned n)
{
    static const BYTE data[4096];
    FIL f;
    UINT bw;
    if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
        return 0;
    while (n--)
        f_write(&f, data, sizeof data, &bw);
    DWORD first = f.obj.sclust;
    f_close(&f);
    return first;
}

UTEST(sav, template_is_what_f_mkfs_writes)
{
    const uint8_t *vbr = sav_template[0].data;
    DWORD serial = vbr[39] | vbr[40] << 8 | vbr[41] << 16 | (DWORD)vbr[42] << 24;
    fattime = serial - SAV_SECTORS; // f_mkfs's serial is sz_vol + get_fattime()
    BYTE work[FF_MAX_SS];
    MKFS_PARM opt = {FM_FAT | FM_SFD, 2, 1, 512, 4096};
    ASSERT_EQ(f_mkfs("REF:", &opt, work, sizeof work), FR_OK);
    fattime = 0;

    // The volume with no file, read through the device, against REF:.
    ASSERT_EQ(fresh(), FR_OK);
    static BYTE tsec[512];
    static const BYTE zeros[512];
    unsigned nonzero = 0;
    for (LBA_t s = 0; s < SAV_SECTORS; s++)
    {
        const BYTE *r = ref[s] ? ref[s] : zeros;
        ASSERT_EQ(sav_disk_read(tsec, s, 1), RES_OK);
        ASSERT_EQ(memcmp(tsec, r, 512), 0);
        nonzero += memcmp(r, zeros, 512) != 0;
    }
    ASSERT_EQ(nonzero, (unsigned)sav_template_count);
    for (uint8_t i = 0; i < sav_template_count; i++)
    {
        ASSERT_GT(sav_template[i].len, 0);
        ASSERT_NE(sav_template[i].data[sav_template[i].len - 1], 0);
        if (i)
            ASSERT_GT(sav_template[i].lba, sav_template[i - 1].lba);
    }
    ASSERT_EQ(sav_template[0].lba, 0);
    ASSERT_EQ(back_size, -1);
}

/* With no file, every call that only reads works on an empty volume and
 * makes nothing. */
UTEST(sav, reads_make_nothing)
{
    ASSERT_EQ(fresh(), FR_OK);
    api_errno err;
    f_stat_t info;
    ASSERT_TRUE(fat_drive.opendir(0, "SAVE:/", &err));
    ASSERT_TRUE(fat_drive.readdir(0, &info, &err));
    ASSERT_EQ(info.fname[0], 0);
    ASSERT_TRUE(fat_drive.closedir(0, &err));
    uint32_t tot, fre;
    ASSERT_EQ(fat_drive.getfree("SAVE:", &tot, &fre, &err), STD_OK);
    ASSERT_GT(tot, 0u);
    ASSERT_EQ(fre, tot);
    char label[12] = "x";
    ASSERT_TRUE(fat_drive.getlabel("SAVE:", label, sizeof label, &err));
    ASSERT_STREQ(label, "");
    ASSERT_LT(fat_std_open("SAVE:/GAME.DAT", FS_RD, &err), 0);
    ASSERT_EQ(err, API_ENOENT);
    ASSERT_FALSE(fat_drive.stat("SAVE:/GAME.DAT", &info, &err));
    ASSERT_EQ(err, API_ENOENT);
    ASSERT_TRUE(fat_drive.stat("SAVE:/", &info, &err));
    ASSERT_TRUE(fat_drive.chdir("SAVE:/", &err));
    char cwd[16];
    ASSERT_TRUE(fat_drive.getcwd(cwd, sizeof cwd, &err));
    ASSERT_STREQ(cwd, "SAVE:/");
    ASSERT_EQ(back_creates, 0u);
    ASSERT_EQ(back_size, -1);
}

/* The first write makes the file, the template first, LBA 0 first, and the
 * write after it. */
UTEST(sav, the_first_write_makes_the_file_template_first)
{
    ASSERT_EQ(fresh(), FR_OK);
    api_errno err;
    ASSERT_TRUE(fat_drive.mkdir("SAVE:/D", &err));
    ASSERT_EQ(back_creates, 1u);
    ASSERT_EQ(back_first_write, 0u);
    ASSERT_EQ(memcmp(back, sav_template[0].data, sav_template[0].len), 0);
    ASSERT_EQ(remount(), FR_OK);
    f_stat_t info;
    ASSERT_TRUE(fat_drive.stat("SAVE:/D", &info, &err));
    ASSERT_EQ(info.fattrib & AM_DIR, AM_DIR);
    ASSERT_EQ(back_creates, 1u);
}

/* With no file there is nothing to keep. With one, whether what the syncs
 * wrote is kept is the host's to say, as the web says while it stores. */
UTEST(sav, what_is_kept_is_the_hosts_once_there_is_a_file)
{
    ASSERT_EQ(fresh(), FR_OK);
    back_kept = SAV_KEEPING;
    ASSERT_EQ(sav_disk_kept(), SAV_KEPT);
    ASSERT_TRUE(put("SAVE:/HI.TXT", "hello"));
    ASSERT_EQ(sav_disk_kept(), SAV_KEEPING);
    back_kept = SAV_LOST;
    ASSERT_EQ(sav_disk_kept(), SAV_LOST);
    back_kept = SAV_KEPT;
    ASSERT_EQ(sav_disk_kept(), SAV_KEPT);
}

/* A file that is there is the volume, read as it is. */
UTEST(sav, a_file_that_is_there_is_read_as_it_is)
{
    ASSERT_EQ(fresh(), FR_OK);
    ASSERT_TRUE(put("SAVE:/HI.TXT", "hello"));
    ASSERT_EQ(remount(), FR_OK);
    char buf[16];
    ASSERT_STREQ(get("SAVE:/HI.TXT", buf, sizeof buf), "hello");
    ASSERT_EQ(back_creates, 1u);
}

/* A file that holds no volume, an empty one too, fails the mount, which
 * stops the program's launch, and nothing is written to it. */
UTEST(sav, a_file_without_a_volume_fails_the_mount)
{
    ASSERT_EQ(fresh(), FR_OK);
    back = malloc(6);
    ASSERT_TRUE(back != NULL);
    memcpy(back, "hello\n", 6);
    back_size = 6;
    ASSERT_EQ(remount(), FR_NO_FILESYSTEM);
    back_size = 0;
    ASSERT_EQ(remount(), FR_NO_FILESYSTEM);
    ASSERT_EQ(back_writes, 0u);
    ASSERT_EQ(back_creates, 0u);
}

/* A file that cannot be made fails the write that needed it, EIO, with
 * nothing made. The volume still reads as the template, and the next write
 * tries again. */
UTEST(sav, a_file_that_cannot_be_made_fails_the_write)
{
    ASSERT_EQ(fresh(), FR_OK);
    back_create_fails = true;
    api_errno err;
    ASSERT_FALSE(fat_drive.mkdir("SAVE:/A", &err));
    ASSERT_EQ(err, API_EIO);
    ASSERT_EQ(back_size, -1);
    ASSERT_EQ(back_writes, 0u);
    f_stat_t info;
    ASSERT_TRUE(fat_drive.stat("SAVE:/", &info, &err));
    ASSERT_TRUE(put("SAVE:/B", "b"));
    ASSERT_EQ(back_creates, 2u);
    char buf[4];
    ASSERT_STREQ(get("SAVE:/B", buf, sizeof buf), "b");
}

/* A .sav with nowhere to go, an installed ROM's on a Pico with no USB
 * drive, or any on a web page without db: SAVE: reads as the empty volume,
 * write-protected, so every write fails, EACCES, with nothing made. */
UTEST(sav, a_file_with_nowhere_to_go_fails_every_write)
{
    ASSERT_EQ(fresh(), FR_OK);
    f_unmount("SAVE:");
    sav_disk_detach();
    sav_disk_attach(NULL, false, 0);
    ASSERT_EQ(f_mount(&fs, "SAVE:", 1), FR_OK);
    api_errno err;
    f_stat_t info;
    ASSERT_TRUE(fat_drive.stat("SAVE:/", &info, &err));
    ASSERT_FALSE(fat_drive.mkdir("SAVE:/A", &err));
    ASSERT_EQ(err, API_EACCES);
    ASSERT_EQ(fat_std_open("SAVE:/B", FS_WR | FS_CREAT | FS_TRUNC, &err), -1);
    ASSERT_EQ(err, API_EACCES);
    ASSERT_EQ(back_creates, 0u);
    ASSERT_EQ(back_size, -1);
}

/* Another emulator that made the file first: it is not this one's to make,
 * so the write fails, EIO, and nothing is written to it. */
UTEST(sav, a_file_made_by_another_is_not_made_again)
{
    ASSERT_EQ(fresh(), FR_OK);
    back = calloc(1, 512);
    ASSERT_TRUE(back != NULL);
    back_size = 512;
    api_errno err;
    ASSERT_FALSE(fat_drive.mkdir("SAVE:/D", &err));
    ASSERT_EQ(err, API_EIO);
    ASSERT_EQ(back_writes, 0u);
}

/* A first write cut short, as by a full host disk, leaves no file, so a
 * later launch finds none to refuse, and the next write makes it again. */
UTEST(sav, a_first_write_cut_short_leaves_no_file)
{
    ASSERT_EQ(fresh(), FR_OK);
    back_write_fails = true;
    api_errno err;
    ASSERT_FALSE(fat_drive.mkdir("SAVE:/D", &err));
    ASSERT_EQ(err, API_EIO);
    ASSERT_EQ(back_creates, 1u);
    ASSERT_EQ(back_size, -1);
    ASSERT_TRUE(fat_drive.mkdir("SAVE:/E", &err));
    ASSERT_EQ(back_creates, 2u);
    ASSERT_EQ(memcmp(back, sav_template[0].data, sav_template[0].len), 0);
    ASSERT_EQ(remount(), FR_OK);
    f_stat_t info;
    ASSERT_TRUE(fat_drive.stat("SAVE:/E", &info, &err));
}

UTEST(sav, a_delete_then_a_write_takes_the_lowest_cluster)
{
    ASSERT_EQ(fresh(), FR_OK);
    DWORD a = put_clusters("SAVE:/A", 2);
    ASSERT_EQ(a, 2u);
    ASSERT_EQ(put_clusters("SAVE:/B", 2), 4u);
    ASSERT_EQ(f_unlink("SAVE:/A"), FR_OK);
    ASSERT_EQ(put_clusters("SAVE:/C", 1), a);
    ASSERT_EQ(remount(), FR_OK);
    ASSERT_EQ(f_unlink("SAVE:/C"), FR_OK);
    ASSERT_EQ(put_clusters("SAVE:/D", 1), a);
}

/* The file ends at the last sector written, and the clusters freed at its
 * end cut it back. Those freed before them are dropped. */
UTEST(sav, the_file_ends_at_the_last_cluster_in_use)
{
    ASSERT_EQ(fresh(), FR_OK);
    ASSERT_TRUE(put("SAVE:/HI.TXT", "hello"));
    // The boot sector, the FATs, the root directory, and one data sector.
    ASSERT_EQ(back_size, (int32_t)((data_lba() + 1) * 512));

    // Three clusters after it, then the first file gone: the file keeps the
    // length of the furthest sector written, and a new file fills from the
    // start.
    DWORD b = put_clusters("SAVE:/B", 3);
    ASSERT_EQ(b, 3u);
    int32_t after_b = back_size;
    ASSERT_EQ(after_b, (int32_t)((data_lba() + 4 * 8) * 512));
    back_drop_len = 0;
    ASSERT_EQ(f_unlink("SAVE:/HI.TXT"), FR_OK);
    ASSERT_EQ(back_drop_off, data_lba() * 512);
    ASSERT_EQ(back_drop_len, 8u * 512);
    ASSERT_EQ(back_size, after_b);
    ASSERT_TRUE(put("SAVE:/HI2.TXT", "again"));
    ASSERT_EQ(back_size, after_b);

    // B, at the end, gone: the file ends where B began.
    ASSERT_EQ(f_unlink("SAVE:/B"), FR_OK);
    ASSERT_EQ(back_size, (int32_t)((data_lba() + 1 * 8) * 512));
    ASSERT_EQ(remount(), FR_OK);
    char buf[8];
    ASSERT_STREQ(get("SAVE:/HI2.TXT", buf, sizeof buf), "again");
}

/* A read the host fails is an error, EIO. */
UTEST(sav, a_read_the_host_fails_is_an_error)
{
    ASSERT_EQ(fresh(), FR_OK);
    ASSERT_TRUE(put("SAVE:/A", "a"));
    ASSERT_EQ(remount(), FR_OK);
    api_errno err;
    uint32_t got;
    char c;
    int fd = fat_std_open("SAVE:/A", FS_RD, &err);
    ASSERT_GE(fd, 0);
    back_read_fails = true;
    ASSERT_EQ(fat_std_read(fd, &c, 1, &got, &err), STD_ERROR);
    ASSERT_EQ(err, API_EIO);
    ASSERT_EQ(fat_std_close(fd, &err), STD_OK);
}

/* A volume with folders, a long name and a label reads back whole when
 * mounted again, and is left for other readers, such as 7-Zip and mtools:
 * TEST_SCRATCH/test_sav.sav. */
UTEST(sav, an_image_reads_back_whole)
{
    ASSERT_EQ(fresh(), FR_OK);
    ASSERT_EQ(f_mkdir("SAVE:/LEVELS"), FR_OK);
    ASSERT_TRUE(put("SAVE:/HISCORE.DAT", "1000 RUMBLE\n"));
    ASSERT_TRUE(put("SAVE:/LEVELS/Level One.txt", "a long name\n"));
    ASSERT_EQ(f_setlabel("SAVE:MYGAME"), FR_OK);
    ASSERT_EQ(remount(), FR_OK);

    api_errno err;
    f_stat_t info;
    ASSERT_TRUE(fat_drive.stat("SAVE:/LEVELS", &info, &err));
    ASSERT_EQ(info.fattrib & AM_DIR, AM_DIR);
    char buf[32];
    ASSERT_STREQ(get("SAVE:/HISCORE.DAT", buf, sizeof buf), "1000 RUMBLE\n");
    ASSERT_STREQ(get("SAVE:/LEVELS/Level One.txt", buf, sizeof buf), "a long name\n");
    char label[12];
    ASSERT_TRUE(fat_drive.getlabel("SAVE:", label, sizeof label, &err));
    ASSERT_STREQ(label, "MYGAME");

    FILE *f = fopen(TEST_SCRATCH "/test_sav.sav", "wb");
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(fwrite(back, 1, (size_t)back_size, f), (size_t)back_size);
    fclose(f);
}

UTEST_MAIN();
