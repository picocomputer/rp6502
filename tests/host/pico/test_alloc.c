/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* FatFs's two allocation policies, on a disk in RAM whose answer to
 * GET_ALLOC_LOWEST a case sets. Lowest-first, which a floppy and a .sav use,
 * fills the hole a deleted file leaves. Round-robin, which every other drive
 * uses, goes on past the last cluster it gave out. */

#include "fatfs/ff.h"
#include "fatfs/diskio.h"
#include "utest.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* A FAT32 volume needs 65525 clusters, so the disk keeps only the sectors
 * that have been written. FAT12 is a 1.44 MB floppy. */
#define SECTORS 70000u
static BYTE *disk[SECTORS];
static LBA_t sectors;
static bool lowest; // the disk's answer to GET_ALLOC_LOWEST
static bool answers; // false: the disk does not know GET_ALLOC_LOWEST

DSTATUS disk_initialize(BYTE p) { return p ? STA_NOINIT : 0; }
DSTATUS disk_status(BYTE p) { return p ? STA_NOINIT : 0; }
DRESULT disk_read(BYTE p, BYTE *b, LBA_t s, UINT c)
{
    (void)p;
    for (; c; c--, s++, b += 512)
        if (disk[s])
            memcpy(b, disk[s], 512);
        else
            memset(b, 0, 512);
    return RES_OK;
}
DRESULT disk_write(BYTE p, const BYTE *b, LBA_t s, UINT c)
{
    (void)p;
    for (; c; c--, s++, b += 512)
    {
        if (!disk[s])
            disk[s] = malloc(512);
        memcpy(disk[s], b, 512);
    }
    return RES_OK;
}
DRESULT disk_ioctl(BYTE p, BYTE cmd, void *b)
{
    (void)p;
    switch (cmd)
    {
    case GET_SECTOR_COUNT:
        *(LBA_t *)b = sectors;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)b = 1;
        return RES_OK;
    case GET_ALLOC_LOWEST:
        if (!answers)
            return RES_PARERR;
        *(BYTE *)b = lowest;
        return RES_OK;
    case CTRL_SYNC:
    case CTRL_TRIM:
        return RES_OK;
    default:
        return RES_PARERR;
    }
}
DWORD get_fattime(void) { return 0; }
int drive_mkfs_capture(BYTE t, DWORD a)
{
    (void)t;
    (void)a;
    return 0;
}
const char *VolumeStr[FF_VOLUMES] = {"MSC0", "MSC1", "MSC2", "MSC3", "MSC4",
                                     "MSC5", "MSC6", "MSC7", "MSC8", "MSC9"};

static FATFS fs;

/* A fresh volume of one sector a cluster, mounted under the policy given. */
static void format(BYTE fmt, bool lowest_first)
{
    for (unsigned s = 0; s < SECTORS; s++)
    {
        free(disk[s]);
        disk[s] = NULL;
    }
    sectors = fmt == FM_FAT32 ? SECTORS : 2880;
    lowest = lowest_first;
    answers = true;
    BYTE work[FF_MAX_SS];
    MKFS_PARM opt = {fmt, 0, 0, 512, 0};
    f_setcp(437);
    f_mkfs("MSC0:", &opt, work, sizeof work);
    f_mount(&fs, "MSC0:", 1);
}

static void remount(void)
{
    f_unmount("MSC0:");
    f_mount(&fs, "MSC0:", 1);
}

/* Writes a file of n clusters and returns its first cluster. */
static DWORD put(const char *name, unsigned n)
{
    static const BYTE data[512];
    FIL f;
    UINT bw;
    if (f_open(&f, name, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
        return 0;
    while (n--)
        f_write(&f, data, sizeof data, &bw);
    DWORD first = f.obj.sclust;
    f_close(&f);
    return first;
}

/* The first cluster of a file of three, after the file before it is deleted
 * and the volume mounted again if asked. */
static DWORD after_a_delete(BYTE fmt, bool lowest_first, bool mount_again)
{
    format(fmt, lowest_first);
    put("MSC0:/A", 3);
    put("MSC0:/B", 3);
    f_unlink("MSC0:/A");
    if (mount_again)
        remount();
    return put("MSC0:/C", 3);
}

UTEST(alloc, lowest_first_fills_the_hole_of_a_deleted_file)
{
    format(FM_FAT, true);
    DWORD a = put("MSC0:/A", 3);
    put("MSC0:/B", 3);
    f_unlink("MSC0:/A");
    ASSERT_EQ(put("MSC0:/C", 3), a);
}

UTEST(alloc, round_robin_goes_on_past_the_last_file)
{
    format(FM_FAT, false);
    DWORD a = put("MSC0:/A", 3);
    DWORD b = put("MSC0:/B", 3);
    f_unlink("MSC0:/A");
    DWORD c = put("MSC0:/C", 3);
    ASSERT_NE(c, a);
    ASSERT_EQ(c, b + 3);
}

UTEST(alloc, a_disk_that_does_not_answer_is_round_robin)
{
    format(FM_FAT, true);
    answers = false;
    remount();
    put("MSC0:/A", 3);
    DWORD b = put("MSC0:/B", 3);
    f_unlink("MSC0:/A");
    ASSERT_EQ(put("MSC0:/C", 3), b + 3);
}

/* A file that grows fills the hole too, from its start. */
UTEST(alloc, lowest_first_grows_a_file_into_the_hole)
{
    format(FM_FAT, true);
    DWORD a = put("MSC0:/A", 3);
    put("MSC0:/B", 3);
    f_unlink("MSC0:/A");
    FIL f;
    UINT bw;
    static const BYTE data[512];
    ASSERT_EQ((int)f_open(&f, "MSC0:/C", FA_WRITE | FA_CREATE_ALWAYS), FR_OK);
    for (int i = 0; i < 3; i++)
        f_write(&f, data, sizeof data, &bw);
    ASSERT_EQ(f.obj.sclust, a);
    ASSERT_EQ(f.clust, a + 2);
    f_close(&f);
}

/* A file whose next cluster is taken goes on in the lowest hole, even one at
 * the first cluster of the volume. */
UTEST(alloc, lowest_first_moves_a_blocked_file_into_the_lowest_hole)
{
    format(FM_FAT, true);
    DWORD a = put("MSC0:/A", 3);
    FIL f;
    UINT bw;
    static const BYTE data[512];
    ASSERT_EQ((int)f_open(&f, "MSC0:/B", FA_WRITE | FA_CREATE_ALWAYS), FR_OK);
    f_write(&f, data, sizeof data, &bw);
    put("MSC0:/C", 1); // the cluster after B's first
    f_unlink("MSC0:/A");
    f_write(&f, data, sizeof data, &bw);
    ASSERT_EQ(f.clust, a);
    f_close(&f);
}

/* A file stretched into the cluster after its last one keeps a hole below it
 * free for the next new file. */
UTEST(alloc, lowest_first_keeps_a_hole_a_stretched_file_passed)
{
    format(FM_FAT, true);
    DWORD a = put("MSC0:/A", 3);
    FIL f;
    UINT bw;
    static const BYTE data[512];
    ASSERT_EQ((int)f_open(&f, "MSC0:/B", FA_WRITE | FA_CREATE_ALWAYS), FR_OK);
    f_write(&f, data, sizeof data, &bw);
    f_unlink("MSC0:/A");
    f_write(&f, data, sizeof data, &bw); // the cluster after B's first
    ASSERT_EQ(f.clust, a + 4);
    f_close(&f);
    ASSERT_EQ(put("MSC0:/C", 1), a);
}

/* An overwritten file is a delete and a create, and its new start is the
 * lowest hole, not the one it left. */
UTEST(alloc, lowest_first_overwrites_a_file_into_a_lower_hole)
{
    format(FM_FAT, true);
    DWORD a = put("MSC0:/A", 3);
    put("MSC0:/B", 3);
    put("MSC0:/C", 3);
    f_unlink("MSC0:/A");
    ASSERT_EQ(put("MSC0:/C", 1), a);
}

/* FAT12 keeps no hint across a mount, so both policies start from the
 * lowest free cluster. */
UTEST(alloc, fat12_starts_lowest_after_a_mount_either_way)
{
    format(FM_FAT, true);
    DWORD a = put("MSC0:/A", 1);
    ASSERT_EQ(after_a_delete(FM_FAT, true, true), a);
    ASSERT_EQ(after_a_delete(FM_FAT, false, true), a);
}

/* FAT32's FSInfo keeps round-robin's last cluster across a mount, and
 * lowest-first passes over it. */
UTEST(alloc, fat32_lowest_first_passes_over_the_fsinfo_hint)
{
    format(FM_FAT32, true);
    DWORD a = put("MSC0:/A", 1);
    ASSERT_EQ(after_a_delete(FM_FAT32, true, true), a);
    ASSERT_NE(after_a_delete(FM_FAT32, false, true), a);
    ASSERT_EQ(after_a_delete(FM_FAT32, true, false), a);
}

UTEST_MAIN();
