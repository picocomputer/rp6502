/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * See sav.h.
 */

#include "osal/fat/sav.h"
#include "core/sys/sst.h"
#include <string.h>

/* What the backing holds this mount: no file, which FatFs has not asked
 * for yet or could not make, or a file with the volume in it. */
static enum
{
    SAV_UNTOUCHED,
    SAV_NO_FILE,
    SAV_VOLUME,
} sav_has;

/* A load keeps the .sav that is mounted, open as it was, or mounts the
 * running program's again. */
#define OSAL_FAT_SAV_SST(X) \
    X(SKIP, sav_has, "set when the backing is opened")
SST_TABLE(osal_fat_sav, OSAL_FAT_SAV_SST)

void sav_disk_attach(bool open)
{
    sav_has = open ? SAV_VOLUME : SAV_UNTOUCHED;
}

bool sav_disk_untouched(void)
{
    return sav_has == SAV_UNTOUCHED;
}

/* A file that cannot be made, or a template that cannot be written, is a
 * drive that is not ready, which FatFs gives for a device it cannot start,
 * and the next call tries again. */
DSTATUS sav_disk_status(void)
{
    return sav_has == SAV_VOLUME ? 0 : STA_NOINIT;
}

static bool sav_write_template(void)
{
    for (uint8_t i = 0; i < sav_template_count; i++)
    {
        const sav_sector_t *t = &sav_template[i];
        if (!sav_back_write((uint32_t)t->lba * SAV_SECTOR_SIZE, t->data, t->len))
            return false;
    }
    return true;
}

/* A file whose template did not all go in holds no volume, so it is
 * removed, and the next try makes it again. */
DSTATUS sav_disk_initialize(void)
{
    if (sav_has != SAV_VOLUME)
    {
        sav_has = SAV_NO_FILE;
        if (sav_back_create())
        {
            if (sav_write_template())
                sav_has = SAV_VOLUME;
            else
                sav_back_remove();
        }
    }
    return sav_disk_status();
}

DRESULT sav_disk_read(BYTE *buff, LBA_t sector, UINT count)
{
    uint32_t len = count * SAV_SECTOR_SIZE;
    int32_t size = sav_back_size();
    if (size < 0)
        return RES_ERROR;
    uint32_t off = (uint32_t)sector * SAV_SECTOR_SIZE;
    uint32_t have = off < (uint32_t)size ? (uint32_t)size - off : 0;
    if (have > len)
        have = len;
    if (have && !sav_back_read(off, buff, have))
        return RES_ERROR;
    memset(buff + have, 0, len - have);
    return RES_OK;
}

DRESULT sav_disk_write(const BYTE *buff, LBA_t sector, UINT count)
{
    return sav_back_write((uint32_t)sector * SAV_SECTOR_SIZE, buff,
                          count * SAV_SECTOR_SIZE)
               ? RES_OK
               : RES_ERROR;
}

DRESULT sav_disk_ioctl(BYTE cmd, void *buff)
{
    switch (cmd)
    {
    case CTRL_SYNC:
        return sav_back_sync() ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = SAV_SECTORS;
        return RES_OK;
    case GET_ALLOC_LOWEST:
        /* Lowest-first keeps the file as short as the files on it allow. */
        *(BYTE *)buff = 1;
        return RES_OK;
#if FF_USE_TRIM
    case CTRL_TRIM:
        sav_back_trim(((LBA_t *)buff)[0], ((LBA_t *)buff)[1]);
        return RES_OK;
#endif
    default:
        return RES_PARERR;
    }
}
