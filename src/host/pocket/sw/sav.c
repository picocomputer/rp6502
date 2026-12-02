/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h) on the Pocket: the
 * running ROM's .sav, a file in FS_SAVES_PATH on the card that sw/fs.c
 * names, through the File slot SLOT_SAV. The host's file commands are all
 * it has, as measured on the owner's Pocket (src/host/pocket/README.md):
 *
 * - Open File makes a file only with both of its flags, and a create into
 *   a folder that is not there answers as if it made one, with a size
 *   table of 0. Every open and resize sets the size table to the file's
 *   size, so a create or a resize is confirmed by it.
 * - A resize, up or down, takes about the same time at any size, 64 MiB in
 *   132 ms, well inside the bridge's deadline, and puts nothing in the
 *   bytes it adds: they hold whatever the card held there, which may be
 *   what the file held before a shrink.
 * - A Slot Write that starts past the end of the file lands at its end,
 *   and a Slot Read wholly past it fails.
 * - The host has no delete, no flush and no close.
 *
 * So the backing keeps the file's size itself, sav_size, which sav.c's
 * sav_end is never above: the size table's at the open, any size at all,
 * and after that what a confirmed resize set. A write within it goes out
 * as it is, so a .sav padded to 64 MiB is never resized. A write past it
 * first resizes the file, once, to the next SAV_GROW boundary at or above
 * its end, counted from the start of the file, so a file of any size is
 * on a boundary after its first growth. The bytes the resize added are
 * written as zeros, but for the sectors of the write itself, before the
 * write: sav.h's gap past the old end reads as zeros, and a FAT the volume
 * grows into is all free. A create is a growth from nothing, so the first
 * write zeros the file it made. A trim resizes the file down to where
 * sav.c cuts it. */

#include "bridge.h"
#include "fs.h"
#include "host/fpga/sw/stage.h"

#include "core/sys/sst.h"
#include "osal/fat/sav.h"

#include <assert.h>

static_assert(SLOT_SAV != SLOT_DEBUG, "the .sav keeps off the debug link's slot");

/* The step the file grows by, in bytes. 64 MiB, the volume, is a
 * multiple of it, so a growth never passes the end of the volume. */
#define SAV_GROW 0x4000u
static_assert((SAV_SECTORS * SAV_SECTOR_SIZE) % SAV_GROW == 0,
              "a growth ends inside the volume");

static const char *sav_card;  /* the .sav's card path while it is open */
static uint32_t sav_size;     /* the file's size on the card */
static uint32_t sav_zeroed;   /* the bytes from here to sav_size hold the
                               * card's old bytes, which the next write
                               * zeros */
static const uint8_t sav_zeros[FILE_WIN_SIZE];

#define SAV_POCKET_SST(X)                                    \
    X(SKIP, sav_card, "set when the backing is opened")      \
    X(SKIP, sav_size, "set when the backing is opened")      \
    X(SKIP, sav_zeroed, "set when the backing is opened")
SST_TABLE(sav_pocket, SAV_POCKET_SST)

/* The size table holds size for the .sav's slot. */
static bool sav_sized(uint32_t size)
{
    uint32_t len;
    return fs_slot_len(SLOT_SAV, &len) && len == size;
}

static bool sav_resize(uint32_t size)
{
    return fs_open(SLOT_SAV, sav_card, FS_DS_RESIZE, size) <= FS_RC_CREATED &&
           sav_sized(size);
}

/* len bytes of src at off, a window at a time. src NULL writes zeros. */
static bool sav_put(uint32_t off, const uint8_t *src, uint32_t len)
{
    while (len)
    {
        uint32_t n = len < FILE_WIN_SIZE ? len : FILE_WIN_SIZE;
        if (!fs_slot_write(SLOT_SAV, off, src ? src : sav_zeros, n))
            return false;
        off += n;
        len -= n;
        if (src)
            src += n;
    }
    return true;
}

/* The card's old bytes in [from, to) written over with zeros. */
static bool sav_zero(uint32_t from, uint32_t to)
{
    return from >= to || sav_put(from, NULL, to - from);
}

/* The file a create made, SAV_GROW bytes of the card's old ones until the
 * first write zeros them, open as an empty volume. */
static sav_back_t sav_made(const char *path, uint32_t *size)
{
    sav_card = path;
    sav_size = SAV_GROW;
    sav_zeroed = 0;
    *size = 0;
    return SAV_BACK_OPEN;
}

/* No sentinel is written to find out whether a file can be made: the
 * first write makes it, and a create that fails is an error to the
 * program. A create is confirmed by the size table. The Pocket is the only
 * host of its .sav, and a launch refuses one of no bytes, so a file of no
 * bytes found by a create is the one sav_back_remove cut, and the create
 * grows it again, as a delete would have let it make it again. */
sav_back_t sav_back_open(const char *path, bool create, uint32_t *size)
{
    uint32_t len;
    uint32_t rc = fs_open(SLOT_SAV, path, 0, 0);
    if (rc <= FS_RC_CREATED)
    {
        if (!fs_slot_len(SLOT_SAV, &len))
            return SAV_BACK_UNREADABLE;
        if (create)
        {
            if (len)
                return SAV_BACK_HELD;
            if (fs_open(SLOT_SAV, path, FS_DS_RESIZE, SAV_GROW) > FS_RC_CREATED ||
                !sav_sized(SAV_GROW))
                return SAV_BACK_UNREADABLE;
            return sav_made(path, size);
        }
        sav_card = path;
        sav_size = sav_zeroed = len;
        *size = len;
        return SAV_BACK_OPEN;
    }
    if (rc != FS_RC_NOT_FOUND)
        return SAV_BACK_UNREADABLE;
    if (!create)
        return SAV_BACK_ABSENT;
    if (fs_open(SLOT_SAV, path, FS_DS_CREATE | FS_DS_RESIZE, SAV_GROW) > FS_RC_CREATED ||
        !sav_sized(SAV_GROW))
        return SAV_BACK_UNREADABLE;
    return sav_made(path, size);
}

/* The Pocket's only drive is SAVE:, so this is asked at the launch of a
 * program with no .sav. Nothing tells without writing whether the folder
 * is there, so the first write finds out. */
sav_back_t sav_back_creatable(const char *path)
{
    (void)path;
    return SAV_BACK_ABSENT;
}

bool sav_back_read(uint32_t off, void *buf, uint32_t len)
{
    char *dst = buf;
    if (!sav_card || off > sav_size || len > sav_size - off)
        return false;
    while (len)
    {
        uint32_t n = len < FILE_XFER_MAX ? len : FILE_XFER_MAX;
        if (!fs_slot_read(SLOT_SAV, off, n))
            return false;
        stage_copy(dst, SLOT_WIN(SLOT_SAV), n);
        dst += n;
        off += n;
        len -= n;
    }
    return true;
}

/* A failed resize leaves sav_size as it was, so the next write past it
 * resizes again. The zeros go before the write, and sav_zeroed moves on
 * only once the write is in, so a write that fails leaves its bytes to be
 * zeroed by the next one. */
bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    if (!sav_card)
        return false;
    uint32_t end = off + len;
    if (end > sav_size)
    {
        uint32_t target = (end + SAV_GROW - 1) / SAV_GROW * SAV_GROW;
        if (!sav_resize(target))
            return false;
        sav_size = target;
    }
    if (!sav_zero(sav_zeroed, off) ||
        !sav_zero(end > sav_zeroed ? end : sav_zeroed, sav_size) ||
        !sav_put(off, buf, len))
        return false;
    sav_zeroed = sav_size;
    return true;
}

/* A Slot Write is on the card when the host answers it, and the host has
 * no flush. */
bool sav_back_sync(void)
{
    return sav_card != NULL;
}

sav_kept_t sav_back_kept(void)
{
    return SAV_KEPT;
}

bool sav_back_truncate(uint32_t size)
{
    if (!sav_card || !sav_resize(size))
        return false;
    sav_size = size;
    if (sav_zeroed > size)
        sav_zeroed = size;
    return true;
}

/* A file keeps the sectors the volume freed. */
void sav_back_drop(uint32_t off, uint32_t len)
{
    (void)off;
    (void)len;
}

/* The host has no close: the slot stays bound to the file until the next
 * Open File on it. */
void sav_back_close(void)
{
    sav_card = NULL;
}

/* The host has no delete, so the file that a create made is cut to
 * nothing. The next create in this launch grows it again. A .sav of no
 * bytes holds no volume, and the next launch of the program refuses it, as
 * on every machine, until it is deleted. */
void sav_back_remove(void)
{
    if (sav_card)
        sav_resize(0);
    sav_back_close();
}
