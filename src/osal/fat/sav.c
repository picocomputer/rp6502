/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * See sav.h.
 */

#include "osal/fat/sav.h"
#include <string.h>

/* The backing holds the volume once it reaches the end of the template's
 * last sector. Short of that, nothing or only a part of the template was
 * written, as when the host's disk filled during the first write, so the
 * volume still reads from the template and the next write writes it again.
 * Nothing but the template is written before that end is reached. */
static bool sav_formatted(int32_t size)
{
    const sav_sector_t *t = &sav_template[sav_template_count - 1];
    return size >= (int32_t)((uint32_t)t->lba * SAV_SECTOR_SIZE + t->len);
}

DRESULT sav_disk_read(BYTE *buff, LBA_t sector, UINT count)
{
    uint32_t len = count * SAV_SECTOR_SIZE;
    int32_t size = sav_back_size();
    if (!sav_formatted(size))
    {
        memset(buff, 0, len);
        for (uint8_t i = 0; i < sav_template_count; i++)
        {
            const sav_sector_t *t = &sav_template[i];
            if (t->lba >= sector && t->lba - sector < count)
                memcpy(buff + (t->lba - sector) * SAV_SECTOR_SIZE, t->data, t->len);
        }
        return RES_OK;
    }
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
    int32_t size = sav_back_size();
    if (!sav_formatted(size))
    {
        if (size < 0 && !sav_back_create())
            return RES_ERROR;
        for (uint8_t i = 0; i < sav_template_count; i++)
        {
            const sav_sector_t *t = &sav_template[i];
            if (!sav_back_write((uint32_t)t->lba * SAV_SECTOR_SIZE, t->data, t->len))
                return RES_ERROR;
        }
    }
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
