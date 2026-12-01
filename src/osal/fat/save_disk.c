/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The diskio of a machine whose only FatFs volume is SAVE: the desktop
 * emulators, the web build, the libretro core and the FPGA hosts, the Pocket
 * and the MiSTer. Volume 0 is SAVE, reached by its name alone, and its block
 * device is sav.h's. A machine with other FatFs volumes, as the Pico has,
 * routes its SAVE volume to sav.h in its own diskio instead.
 */

#include "osal/fat/sav.h"
#include "core/sys/sst.h"
#include "core/tim/tim.h"
#include <assert.h>

static_assert(FF_VOLUMES == 1);
const char *VolumeStr[FF_VOLUMES] = {"SAVE"};

#define OSAL_FAT_SAVE_DISK_SST(X) \
    X(SKIP, VolumeStr, "fixed at build")
SST_TABLE(osal_fat_save_disk, OSAL_FAT_SAVE_DISK_SST)

DSTATUS disk_status(BYTE pdrv)
{
    return pdrv == 0 ? sav_disk_status() : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    return pdrv == 0 ? sav_disk_initialize() : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    return pdrv == 0 ? sav_disk_read(buff, sector, count) : RES_PARERR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    return pdrv == 0 ? sav_disk_write(buff, sector, count) : RES_PARERR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    return pdrv == 0 ? sav_disk_ioctl(cmd, buff) : RES_PARERR;
}

/* Local time, which is what a FAT stamp holds, by the machine's clock and
 * zone (core/tim/tim.h). A clock outside the years a stamp can hold gives
 * the nearest end, and none at all the first day. */
DWORD get_fattime(void)
{
    tim_spec_t now;
    tim_tm_t tm;
    if (!tim_get_time(&now) || !tim_localtime(now.sec, &tm) || tm.tm_year < 80)
        return (DWORD)(1 << 21 | 1 << 16); /* 1980-01-01 */
    if (tm.tm_year > 207)
        return (DWORD)(127u << 25 | 12 << 21 | 31 << 16 | 23 << 11 | 59 << 5 | 29);
    return (DWORD)((DWORD)(tm.tm_year - 80) << 25 | (DWORD)(tm.tm_mon + 1) << 21 |
                   (DWORD)tm.tm_mday << 16 | (DWORD)tm.tm_hour << 11 |
                   (DWORD)tm.tm_min << 5 | (DWORD)tm.tm_sec / 2);
}
