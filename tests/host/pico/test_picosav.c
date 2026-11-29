/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The Pico's SAVE:, osal/fat/sav.c over osal/pico/sav.c, its .sav a file on
 * MSC0:, a USB drive in RAM whose sectors hold stale bytes until written,
 * as a used stick does. The .sav is made, written and removed from inside
 * FatFs calls on SAVE:, so these cases check what that nesting needs: the
 * name a call on SAVE: is working on survives its first write, and a gap
 * in the .sav reads as zeros, not as what the stick held. */

#include "osal/fat/sav.h"
#include "fatfs/ff.h"
#include "fatfs/diskio.h"
#include "utest.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define MSC_SECTORS 16384u /* 8 MB, FAT16 */
#define STALE 0xAA
#define SAV_PATH "MSC0:/GAMES/HOPPER.sav"

/* MSC0:, every sector a pointer, NULL for one never written. */
static BYTE *msc[MSC_SECTORS];

DSTATUS disk_initialize(BYTE p) { return p ? sav_disk_initialize() : 0; }
DSTATUS disk_status(BYTE p) { return p ? sav_disk_status() : 0; }
DRESULT disk_read(BYTE p, BYTE *b, LBA_t s, UINT c)
{
    if (p)
        return sav_disk_read(b, s, c);
    for (; c; c--, s++, b += 512)
        if (msc[s])
            memcpy(b, msc[s], 512);
        else
            memset(b, STALE, 512);
    return RES_OK;
}
DRESULT disk_write(BYTE p, const BYTE *b, LBA_t s, UINT c)
{
    if (p)
        return sav_disk_write(b, s, c);
    for (; c; c--, s++, b += 512)
    {
        if (!msc[s])
            msc[s] = malloc(512);
        memcpy(msc[s], b, 512);
    }
    return RES_OK;
}
DRESULT disk_ioctl(BYTE p, BYTE cmd, void *b)
{
    if (p)
        return sav_disk_ioctl(cmd, b);
    switch (cmd)
    {
    case GET_SECTOR_COUNT:
        *(LBA_t *)b = MSC_SECTORS;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)b = 1;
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
    (void)t, (void)a;
    return 0;
}
const char *VolumeStr[FF_VOLUMES] = {"MSC0", "SAVE"};

static FATFS msc_fs, save_fs;

/* A stick with a GAMES folder, the ROM's, and SAVE: mounted with no .sav,
 * as save_mount mounts it. */
static void fresh(void)
{
    f_unmount("SAVE:");
    sav_disk_detach();
    f_unmount("MSC0:");
    for (unsigned s = 0; s < MSC_SECTORS; s++)
    {
        free(msc[s]);
        msc[s] = NULL;
    }
    f_setcp(437);
    BYTE work[FF_MAX_SS];
    MKFS_PARM opt = {FM_FAT | FM_SFD, 0, 0, 0, 0};
    f_mkfs("MSC0:", &opt, work, sizeof work);
    f_mount(&msc_fs, "MSC0:", 1);
    f_mkdir("MSC0:/GAMES");
    uint32_t size;
    sav_back_t found = sav_back_open(SAV_PATH, false, &size);
    sav_disk_attach(SAV_PATH, found == SAV_BACK_OPEN, size);
    f_mount(&save_fs, "SAVE:", 1);
}

static FSIZE_t sav_size(void)
{
    FILINFO fi;
    return f_stat(SAV_PATH, &fi) == FR_OK ? fi.fsize : (FSIZE_t)-1;
}

UTEST(pico_sav, reads_make_no_sav)
{
    fresh();
    DIR d;
    FILINFO fi;
    ASSERT_EQ((int)f_opendir(&d, "SAVE:/"), FR_OK);
    ASSERT_EQ((int)f_readdir(&d, &fi), FR_OK);
    ASSERT_EQ(fi.fname[0], 0);
    f_closedir(&d);
    ASSERT_EQ((int)f_stat("SAVE:/HISCORE", &fi), FR_NO_FILE);
    ASSERT_EQ(sav_size(), (FSIZE_t)-1);
}

/* f_mkdir has the new name in its buffer while its first write, of the FAT,
 * makes the .sav on MSC0:, and registers the name after. */
UTEST(pico_sav, a_first_write_keeps_the_name_it_is_making)
{
    fresh();
    static const char name[] = "SAVE:/A folder with a long name, more than one entry of LFN";
    ASSERT_EQ((int)f_mkdir(name), FR_OK);
    FILINFO fi;
    ASSERT_EQ((int)f_stat(name, &fi), FR_OK);
    ASSERT_STREQ(fi.fname, name + 6);
    ASSERT_TRUE(sav_size() > 0);
}

/* The template's sectors are far apart, so the .sav has gaps from its first
 * write, which read as zeros on SAVE: and in the file itself. */
UTEST(pico_sav, a_gap_in_the_sav_is_zeros)
{
    fresh();
    FIL f;
    UINT n;
    ASSERT_EQ((int)f_open(&f, "SAVE:/HISCORE", FA_WRITE | FA_CREATE_NEW), FR_OK);
    ASSERT_EQ((int)f_write(&f, "42", 2, &n), FR_OK);
    ASSERT_EQ((int)f_close(&f), FR_OK);
    FSIZE_t size = sav_size();
    ASSERT_TRUE(size > 512);
    f_unmount("SAVE:");
    sav_disk_detach();
    ASSERT_EQ((int)f_open(&f, SAV_PATH, FA_READ), FR_OK);
    BYTE *all = malloc((size_t)size);
    ASSERT_EQ((int)f_read(&f, all, (UINT)size, &n), FR_OK);
    ASSERT_EQ((FSIZE_t)n, size);
    f_close(&f);
    /* A sector of nothing but the stick's old bytes is one no write gave
     * the .sav. */
    unsigned stale = 0;
    for (FSIZE_t at = 0; at + 512 <= size; at += 512)
    {
        unsigned same = 0;
        for (unsigned i = 0; i < 512; i++)
            same += all[at + i] == STALE;
        stale += same == 512;
    }
    free(all);
    ASSERT_EQ(stale, 0u);
    uint32_t back;
    ASSERT_EQ((int)sav_back_open(SAV_PATH, false, &back), (int)SAV_BACK_OPEN);
    sav_disk_attach(SAV_PATH, true, back);
    ASSERT_EQ((int)f_mount(&save_fs, "SAVE:", 1), FR_OK);
    char buf[3] = {0};
    ASSERT_EQ((int)f_open(&f, "SAVE:/HISCORE", FA_READ), FR_OK);
    ASSERT_EQ((int)f_read(&f, buf, 2, &n), FR_OK);
    f_close(&f);
    ASSERT_STREQ(buf, "42");
}

/* What the program wrote is there when the program starts again, and the
 * .sav is a file that another program on the stick cannot open while
 * SAVE: has it. */
UTEST(pico_sav, the_sav_is_kept_and_held)
{
    fresh();
    FIL f;
    UINT n;
    ASSERT_EQ((int)f_open(&f, "SAVE:/SLOT0", FA_WRITE | FA_CREATE_NEW), FR_OK);
    ASSERT_EQ((int)f_write(&f, "level 3", 7, &n), FR_OK);
    ASSERT_EQ((int)f_close(&f), FR_OK);
    FIL other;
    ASSERT_EQ((int)f_open(&other, SAV_PATH, FA_READ), FR_LOCKED);
    f_unmount("SAVE:");
    sav_disk_detach();
    uint32_t size;
    ASSERT_EQ((int)sav_back_open(SAV_PATH, false, &size), (int)SAV_BACK_OPEN);
    ASSERT_EQ((FSIZE_t)size, sav_size());
    sav_disk_attach(SAV_PATH, true, size);
    ASSERT_EQ((int)f_mount(&save_fs, "SAVE:", 1), FR_OK);
    char buf[8] = {0};
    ASSERT_EQ((int)f_open(&f, "SAVE:/SLOT0", FA_READ), FR_OK);
    ASSERT_EQ((int)f_read(&f, buf, 7, &n), FR_OK);
    f_close(&f);
    ASSERT_STREQ(buf, "level 3");
}

/* A .sav that is a read-only file, or a folder that is not there. */
UTEST(pico_sav, an_open_says_what_it_found)
{
    fresh();
    uint32_t size;
    ASSERT_EQ((int)sav_back_open("MSC0:/NONE/X.sav", false, &size), (int)SAV_BACK_ABSENT);
    ASSERT_EQ((int)sav_back_open("MSC0:/NONE/X.sav", true, &size), (int)SAV_BACK_ABSENT);
    FIL f;
    ASSERT_EQ((int)f_open(&f, "MSC0:/RO.sav", FA_WRITE | FA_CREATE_NEW), FR_OK);
    f_close(&f);
    ASSERT_EQ((int)f_chmod("MSC0:/RO.sav", AM_RDO, AM_RDO), FR_OK);
    ASSERT_EQ((int)sav_back_open("MSC0:/RO.sav", false, &size), (int)SAV_BACK_READONLY);
    ASSERT_EQ((int)sav_back_open("MSC0:/RO.sav", true, &size), (int)SAV_BACK_HELD);
}

UTEST_MAIN();
