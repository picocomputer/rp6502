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

/* What this mount has: nothing, no file yet, or a file of sav_end bytes,
 * which every write and truncate keeps up to date, so a read never asks the
 * host how long the file is. */
static enum
{
    SAV_DETACHED,
    SAV_NO_FILE,
    SAV_FILE,
} sav_has;
static const char *sav_path;
static uint32_t sav_end;

/* A load keeps the .sav that is mounted, open as it was, or mounts the
 * running program's again (osal/fat/save.c). */
#define OSAL_FAT_SAV_SST(X)                                               \
    X(SKIP, sav_has, "set when the backing is opened")                    \
    X(SKIP, sav_path, "set when the backing is opened")                   \
    X(SKIP, sav_end, "set when the backing is opened")
SST_TABLE(osal_fat_sav, OSAL_FAT_SAV_SST)

void sav_disk_attach(const char *path, bool open, uint32_t size)
{
    sav_path = path;
    sav_has = open ? SAV_FILE : SAV_NO_FILE;
    sav_end = open ? size : 0;
}

void sav_disk_detach(void)
{
    if (sav_has == SAV_FILE)
        sav_back_close();
    sav_has = SAV_DETACHED;
    sav_path = NULL;
    sav_end = 0;
}

/* The volume is ready while it is mounted, with a file or without one, and
 * write-protected with nowhere to put the file. */
DSTATUS sav_disk_status(void)
{
    if (sav_has == SAV_DETACHED)
        return STA_NOINIT;
    return sav_path ? 0 : STA_PROTECT;
}

DSTATUS sav_disk_initialize(void)
{
    return sav_disk_status();
}

/* The sectors of the template that start in [off, off + len), into buff,
 * which holds zeros there already. */
static void sav_read_template(BYTE *buff, uint32_t off, uint32_t len)
{
    for (uint8_t i = 0; i < sav_template_count; i++)
    {
        const sav_sector_t *t = &sav_template[i];
        uint32_t at = (uint32_t)t->lba * SAV_SECTOR_SIZE;
        if (at >= off && at < off + len)
            memcpy(buff + (at - off), t->data, t->len);
    }
}

DRESULT sav_disk_read(BYTE *buff, LBA_t sector, UINT count)
{
    if (sav_has == SAV_DETACHED)
        return RES_NOTRDY;
    uint32_t len = count * SAV_SECTOR_SIZE;
    uint32_t off = (uint32_t)sector * SAV_SECTOR_SIZE;
    uint32_t have = off < sav_end ? sav_end - off : 0;
    if (have > len)
        have = len;
    if (have && !sav_back_read(off, buff, have))
        return RES_ERROR;
    memset(buff + have, 0, len - have);
    if (sav_has == SAV_NO_FILE)
        sav_read_template(buff, off, len);
    return RES_OK;
}

static bool sav_write(uint32_t off, const void *buf, uint32_t len)
{
    if (!sav_back_write(off, buf, len))
        return false;
    if (off + len > sav_end)
        sav_end = off + len;
    return true;
}

/* The file of a first write, made with the template in it, LBA 0 first. One
 * whose template did not all go in holds no volume, so it is removed. */
static bool sav_make(void)
{
    uint32_t size;
    if (sav_back_open(sav_path, true, &size) != SAV_BACK_OPEN)
        return false;
    sav_has = SAV_FILE;
    sav_end = 0;
    for (uint8_t i = 0; i < sav_template_count; i++)
    {
        const sav_sector_t *t = &sav_template[i];
        if (!sav_write((uint32_t)t->lba * SAV_SECTOR_SIZE, t->data, t->len))
            return false;
    }
    return true;
}

/* A first write that did not all go in leaves no file, as if it had never
 * been made, and the volume reads as the template again. */
DRESULT sav_disk_write(const BYTE *buff, LBA_t sector, UINT count)
{
    if (sav_has == SAV_DETACHED)
        return RES_NOTRDY;
    if (!sav_path)
        return RES_WRPRT;
    bool first = sav_has == SAV_NO_FILE;
    if ((!first || sav_make()) &&
        sav_write((uint32_t)sector * SAV_SECTOR_SIZE, buff, count * SAV_SECTOR_SIZE))
        return RES_OK;
    if (first && sav_has == SAV_FILE)
    {
        sav_back_remove();
        sav_has = SAV_NO_FILE;
        sav_end = 0;
    }
    return RES_ERROR;
}

/* Lowest-first allocation keeps the files at the start of the volume, so
 * the clusters freed at its end cut the file back to the last one in use.
 * Those freed before it are the backing's to drop. With no file, a trim has
 * nothing to cut. */
static void sav_trim(LBA_t first, LBA_t last)
{
    uint32_t from = (uint32_t)first * SAV_SECTOR_SIZE;
    uint32_t to = ((uint32_t)last + 1) * SAV_SECTOR_SIZE;
    if (sav_has != SAV_FILE || from >= sav_end)
        return;
    if (to < sav_end)
        sav_back_drop(from, to - from);
    else if (sav_back_truncate(from))
        sav_end = from;
}

sav_kept_t sav_disk_kept(void)
{
    return sav_has == SAV_FILE ? sav_back_kept() : SAV_KEPT;
}

DRESULT sav_disk_ioctl(BYTE cmd, void *buff)
{
    if (sav_has == SAV_DETACHED)
        return RES_NOTRDY;
    switch (cmd)
    {
    case CTRL_SYNC:
        return sav_has != SAV_FILE || sav_back_sync() ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = SAV_SECTORS;
        return RES_OK;
    case GET_ALLOC_LOWEST:
        *(BYTE *)buff = 1;
        return RES_OK;
#if FF_USE_TRIM
    case CTRL_TRIM:
        sav_trim(((LBA_t *)buff)[0], ((LBA_t *)buff)[1]);
        return RES_OK;
#endif
    default:
        return RES_PARERR;
    }
}
