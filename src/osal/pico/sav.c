/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h) on the Pico: the
 * program's .sav, a file on one of its USB drives, beside the ROM it was
 * started from, or in the working directory for an installed ROM
 * (osal/fat/save.c names it). The path names its drive, MSC0: to MSC9:, so
 * it holds wherever the program moves the current drive.
 *
 * Apart from the open at a launch and the close that ends the mount, these
 * are FatFs calls on a USB drive made from inside a FatFs call on SAVE:,
 * whose block device asks for them. The create of the first write and the
 * remove of one cut short parse a path, which is safe only because each
 * volume has a name buffer of its own (an RP6502 change to ff.c): the call
 * on SAVE: may be part way through a name of its own when it writes.
 */

#include "osal/fat/fat.h"
#include "osal/fat/sav.h"
#include "fatfs/ff.h"
#include <assert.h>

static_assert(FAT_SAV_FIL == 1);
static FIL sav_fil;
static const char *sav_path; /* the .sav's path while it is open */

sav_back_t sav_back_open(const char *path, bool create, uint32_t *size)
{
    FRESULT fr = f_open(&sav_fil, path,
                        FA_READ | FA_WRITE | (create ? FA_CREATE_NEW : FA_OPEN_EXISTING));
    switch (fr)
    {
    case FR_OK:
        sav_path = path;
        *size = (uint32_t)f_size(&sav_fil);
        return SAV_BACK_OPEN;
    case FR_NO_FILE:
    case FR_NO_PATH:
        return SAV_BACK_ABSENT;
    case FR_EXIST:
        return SAV_BACK_HELD;
    case FR_DENIED:
    case FR_WRITE_PROTECTED:
        return SAV_BACK_READONLY;
    default:
        return SAV_BACK_UNREADABLE;
    }
}

/* Only a machine whose one drive is SAVE: asks, and the Pico has its USB
 * drives too, so its first write finds out instead. */
sav_back_t sav_back_creatable(const char *path)
{
    (void)path;
    return SAV_BACK_ABSENT;
}

bool sav_back_read(uint32_t off, void *buf, uint32_t len)
{
    UINT got;
    return f_lseek(&sav_fil, off) == FR_OK &&
           f_read(&sav_fil, buf, len, &got) == FR_OK && got == len;
}

/* A seek past the end gives the file clusters that hold whatever was on
 * the drive before, so a gap is written as zeros first. */
bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    static const uint8_t zeros[FF_MAX_SS];
    UINT put;
    uint32_t end = (uint32_t)f_size(&sav_fil);
    if (f_lseek(&sav_fil, off < end ? off : end) != FR_OK)
        return false;
    while (end < off)
    {
        UINT n = off - end < sizeof zeros ? (UINT)(off - end) : sizeof zeros;
        if (f_write(&sav_fil, zeros, n, &put) != FR_OK || put != n)
            return false;
        end += n;
    }
    return f_write(&sav_fil, buf, len, &put) == FR_OK && put == len;
}

bool sav_back_sync(void)
{
    return f_sync(&sav_fil) == FR_OK;
}

/* The sync kept it, or said it had not. */
sav_kept_t sav_back_kept(void)
{
    return SAV_KEPT;
}

bool sav_back_truncate(uint32_t size)
{
    return f_lseek(&sav_fil, size) == FR_OK && f_truncate(&sav_fil) == FR_OK;
}

/* A file keeps the sectors the volume freed. */
void sav_back_drop(uint32_t off, uint32_t len)
{
    (void)off;
    (void)len;
}

void sav_back_close(void)
{
    if (sav_path)
        f_close(&sav_fil);
    sav_path = NULL;
}

void sav_back_remove(void)
{
    const char *path = sav_path;
    sav_back_close();
    if (path)
        f_unlink(path);
}
