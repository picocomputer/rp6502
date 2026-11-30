/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The backing of SAVE:'s block device (osal/fat/sav.h) on the MiSTer: the
 * running ROM's .sav, which Main mounts on hps_io's SD slot 0 inside each
 * Load ROM, through the block requests of sw/bridge.h. Main_MiSTer serves
 * them by its own rules (user_io.cpp, user_io_poll), which README.md's The
 * save has in full:
 *
 * - With no file, a write of block 0 makes it, holding just that
 *   request's bytes. A create that fails drops every write after it.
 * - A write lands only when its first block is at or below the file's
 *   last, floor(size / 512). Past that it is dropped, and the core is not
 *   told. One that starts there and runs past the end grows the file. A
 *   card that fills keeps less, and nothing tells either.
 * - A read past the end of the file is zeros, or 0xFF before the file is
 *   made. A read fills Main's own 16 KiB buffer, and what of it is past
 *   the end of the file is what an earlier read left there.
 * - Nothing truncates or removes the file.
 *
 * So the backing keeps the file's size itself, in SD_SIZE, which the mount
 * sets to Main's, any size at all, and only a growth this unit has seen
 * land moves, so it is never past Main's own, and sav.c's sav_end is never
 * past it. It is kept in mister_core, not here, so the OSD's reset, which
 * runs the ROM again on the same mount and boots this firmware afresh,
 * finds the size the file grew to. Nothing is read at or past it.
 *
 * A write within it goes out as it is, a whole block at a time, a block it
 * covers only in part read first, so a .sav padded to 64 MiB never grows.
 * A write past it first grows the file to the next SAV_GROW boundary at or
 * above its end, counted from the start of the file, by appending from
 * the block that holds the old end, so every request starts at or below
 * Main's last block. The append carries zeros, the bytes of a partial last
 * block the file had, read first, and the write's own bytes where they
 * fall in it. Its last block carries a marker, which is read back: Main
 * reports nothing, a write it dropped reads as zeros, or 0xFF, and the
 * marker is neither, and new at every growth, so it is never what Main's
 * buffer kept from before, and it is read from a block other than the one
 * its request started at, so the tail of a block the card kept only part
 * of is never the rest of it. That block is then written again with what
 * belongs there, and on a match the size moves. A growth
 * from nothing is the create, whose block 0 is read back too. One that
 * does not match is an error to the program, with the size where it was,
 * so the next write grows from there again, and never past Main's. */

#include "bridge.h"

#include "core/sys/sst.h"
#include "osal/fat/sav.h"

#include <assert.h>
#include <string.h>

/* The step the file grows by, in bytes, one request's worth. 64 MiB, the
 * volume, is a multiple of it, so a growth never passes the end of the
 * volume. */
#define SAV_GROW 0x4000u
static_assert(SAV_GROW <= SD_BUF_SIZE && SAV_GROW % SD_BLOCK == 0,
              "a growth's blocks fit a request");
static_assert((SAV_SECTORS * SAV_SECTOR_SIZE) % SAV_GROW == 0,
              "a growth ends inside the volume");
static_assert(SAV_SECTOR_SIZE == SD_BLOCK, "a sector is a block");

#define SAV_MAX_BLOCKS (SD_BUF_SIZE / SD_BLOCK)

/* The first word of every marker, so none is all zeros or all 0xFF. */
#define SAV_MARK 0x52503635u

static bool sav_open;      /* between an open and its close */
static uint8_t sav_mount;  /* SD_IMG_COUNT of the mount the launch found */
static uint32_t sav_marks; /* markers written, so each is new */
/* The bytes the file held in the old end's block, in a growth. */
static uint8_t sav_kept[SD_BLOCK];

#define SAV_MISTER_SST(X)                                \
    X(SKIP, sav_open, "set when the backing is opened")  \
    X(SKIP, sav_mount, "set when the backing is opened") \
    X(SKIP, sav_marks, "only makes each marker new")     \
    X(SKIP, sav_kept, "scratch, dead outside a growth")
SST_TABLE(sav_mister, SAV_MISTER_SST)

/* The file's size as the backing keeps it. A .sav of 4 GiB or more is past
 * every byte of the volume, so it is taken as the most there is. */
static uint32_t sav_size(void)
{
    return SD_SIZE_HI ? UINT32_MAX : SD_SIZE;
}

/* One request of blocks at lba, run to its end. A new mount means the
 * slot holds another .sav, whose program has replaced this one. */
static bool sav_io(uint32_t op, uint32_t lba, uint32_t blocks)
{
    if (SD_IMG_COUNT(SD_IMG) != sav_mount)
        return false;
    SD_LBA = lba;
    SD_CTL = op | SD_CTL_BLOCKS(blocks);
    uint32_t st;
    while ((st = SD_CTL) & SD_CTL_BUSY)
        ;
    return !(st & SD_CTL_DROPPED);
}

/* The buffer holds 32-bit words, so a byte goes in by its word. */
static void sav_buf_byte(uint32_t at, uint8_t b)
{
    uint32_t sh = (at & 3u) * 8u;
    uint32_t w = SD_BUF[at >> 2];
    SD_BUF[at >> 2] = (w & ~(0xFFu << sh)) | (uint32_t)b << sh;
}

/* n bytes of src into the buffer at at, or zeros with no src. */
static void sav_buf_put(uint32_t at, const uint8_t *src, uint32_t n)
{
    while (n && (at & 3u))
    {
        sav_buf_byte(at++, src ? *src++ : 0);
        n--;
    }
    for (; n >= 4; n -= 4, at += 4)
    {
        uint32_t w = 0;
        if (src)
        {
            memcpy(&w, src, 4);
            src += 4;
        }
        SD_BUF[at >> 2] = w;
    }
    while (n--)
        sav_buf_byte(at++, src ? *src++ : 0);
}

/* n bytes of the buffer from at into dst. */
static void sav_buf_get(uint32_t at, uint8_t *dst, uint32_t n)
{
    while (n)
    {
        uint32_t w = SD_BUF[at >> 2] >> (at & 3u) * 8u;
        for (uint32_t k = at & 3u; k < 4 && n; k++, n--, at++)
        {
            *dst++ = (uint8_t)w;
            w >>= 8;
        }
    }
}

/* The bytes of the write [off, off + len) that fall in the blocks from lba
 * that the buffer holds, put where they go in it. */
static void sav_buf_write(uint32_t lba, uint32_t blocks, uint32_t off,
                          const uint8_t *src, uint32_t len)
{
    uint32_t from = lba * SD_BLOCK, to = from + blocks * SD_BLOCK;
    uint32_t a = off > from ? off : from;
    uint32_t b = off + len < to ? off + len : to;
    if (a < b)
        sav_buf_put(a - from, src + (a - off), b - a);
}

static uint32_t sav_mark_word(uint32_t seed, uint32_t i)
{
    if (!i)
        return SAV_MARK;
    uint32_t x = seed ^ i * 0x9E3779B9u;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

/* A marker for block lba no earlier one was: the count of markers, and
 * the uptime, for one that a firmware booted afresh writes. */
static uint32_t sav_mark_seed(uint32_t lba)
{
    sav_marks++;
    return lba ^ sav_marks * 0x85EBCA77u ^ UPTIME_LO * 0xC2B2AE3Du;
}

/* The marker in, or as, the buffer's block at at. */
static void sav_mark_put(uint32_t at, uint32_t seed)
{
    for (uint32_t i = 0; i < SD_BLOCK / 4; i++)
        SD_BUF[(at >> 2) + i] = sav_mark_word(seed, i);
}

static bool sav_mark_is(uint32_t at, uint32_t seed)
{
    for (uint32_t i = 0; i < SD_BLOCK / 4; i++)
        if (SD_BUF[(at >> 2) + i] != sav_mark_word(seed, i))
            return false;
    return true;
}

/* The buffer's first block is block 0 as the create sent it: zeros, with
 * the write's bytes that fall in it. A create Main failed reads 0xFF. */
static bool sav_block0_is(uint32_t off, const uint8_t *src, uint32_t len)
{
    for (uint32_t i = 0; i < SD_BLOCK; i++)
    {
        uint8_t b;
        sav_buf_get(i, &b, 1);
        uint8_t want = i >= off && i - off < len ? src[i - off] : 0;
        if (b != want)
            return false;
    }
    return true;
}

/* The file grown to hold [off, off + len), past size, as the top of this
 * file has it. On success the append has written the bytes of the write
 * from the block that held the old end.
 *
 * The marker is read back from a block other than the one its request
 * started at. Main serves the read from the buffer the write left: a block
 * the card kept only part of reads that part, then the buffer's bytes past
 * it, which, read where the request wrote, would be the rest of the same
 * marker. Read from another block, they are some other block's.
 *
 * The marker's block is written again with what belongs there, whether
 * the marker matched or not: when it is also the old end's block, the
 * marker went over the bytes the file held there. */
static bool sav_grow(uint32_t size, uint32_t off, const uint8_t *src,
                     uint32_t len)
{
    uint32_t end = off + len;
    uint32_t target = (end + SAV_GROW - 1) / SAV_GROW * SAV_GROW;
    uint32_t first = size / SD_BLOCK;
    uint32_t last = target / SD_BLOCK - 1;
    uint32_t keep = size % SD_BLOCK;
    uint32_t seed = sav_mark_seed(last);
    uint32_t lba = first, blocks = 0;
    while (lba <= last)
    {
        blocks = last + 1 - lba;
        if (blocks > SAV_MAX_BLOCKS)
            blocks = SAV_MAX_BLOCKS;
        uint32_t from = 0;
        /* The bytes of the old end's block past the file's end are
         * Main's stale ones, so only those before it are kept. */
        if (lba == first && keep)
        {
            if (!sav_io(SD_CTL_READ, first, 1))
                return false;
            sav_buf_get(0, sav_kept, keep);
            from = keep;
        }
        sav_buf_put(from, NULL, blocks * SD_BLOCK - from);
        sav_buf_write(lba, blocks, off, src, len);
        if (lba + blocks > last)
            sav_mark_put((last - lba) * SD_BLOCK, seed);
        if (!sav_io(SD_CTL_WRITE, lba, blocks))
            return false;
        lba += blocks;
    }
    uint32_t at = last + 1 - blocks == last ? last - 1 : last;
    bool grown = sav_io(SD_CTL_READ, at, last + 1 - at) &&
                 sav_mark_is((last - at) * SD_BLOCK, seed);
    if (grown && !size)
        grown = sav_io(SD_CTL_READ, 0, 1) && sav_block0_is(off, src, len);
    sav_buf_put(0, NULL, SD_BLOCK);
    if (last == first && keep)
        sav_buf_put(0, sav_kept, keep);
    sav_buf_write(last, 1, off, src, len);
    if (!sav_io(SD_CTL_WRITE, last, 1) || !grown)
        return false;
    SD_SIZE = target;
    return true;
}

/* [off, off + len) written within the file, size bytes long, a request's
 * blocks at a time. Blocks the write covers only in part are read first,
 * and their bytes at or past size, Main's stale ones, zeroed. */
static bool sav_put(uint32_t size, uint32_t off, const uint8_t *src,
                    uint32_t len)
{
    while (len)
    {
        uint32_t skip = off % SD_BLOCK;
        uint32_t n = len < SD_BUF_SIZE - skip ? len : SD_BUF_SIZE - skip;
        uint32_t lba = off / SD_BLOCK;
        uint32_t blocks = (skip + n + SD_BLOCK - 1) / SD_BLOCK;
        if (skip || (skip + n) % SD_BLOCK)
        {
            if (!sav_io(SD_CTL_READ, lba, blocks))
                return false;
            uint32_t at = lba * SD_BLOCK, span = blocks * SD_BLOCK;
            if (at + span > size)
                sav_buf_put(size - at, NULL, at + span - size);
        }
        sav_buf_put(skip, src, n);
        if (!sav_io(SD_CTL_WRITE, lba, blocks))
            return false;
        off += n;
        src += n;
        len -= n;
    }
    return true;
}

/* Main makes the file at the first write, so a create opens nothing yet:
 * the first write's growth from no bytes makes it, and confirms it. The
 * launch found no file, and a create that came to nothing in this launch,
 * which sav_back_remove cannot take back, left what landed of it within
 * SD_SIZE, which the next create writes over. Main is the .sav's only
 * host, so nothing else makes one first. */
sav_back_t sav_back_open(const char *path, bool create, uint32_t *size)
{
    (void)path;
    uint32_t img = SD_IMG;
    if (!(img & SD_IMG_MOUNTED))
        return SAV_BACK_UNREADABLE;
    if (img & SD_IMG_READONLY)
        return SAV_BACK_READONLY;
    if (create)
    {
        if (SD_IMG_COUNT(img) != sav_mount)
            return SAV_BACK_UNREADABLE;
        sav_open = true;
        *size = 0;
        return SAV_BACK_OPEN;
    }
    sav_mount = (uint8_t)SD_IMG_COUNT(img);
    uint32_t bytes = sav_size();
    if (!bytes)
        return SAV_BACK_ABSENT;
    sav_open = true;
    *size = bytes;
    return SAV_BACK_OPEN;
}

/* SAVE: is the MiSTer's only drive, so this is asked at the launch of a
 * program with no .sav. Main makes the file where it keeps the core's
 * saves, at the first write, and nothing tells before then whether it
 * can. */
sav_back_t sav_back_creatable(const char *path)
{
    (void)path;
    return SAV_BACK_ABSENT;
}

bool sav_back_read(uint32_t off, void *buf, uint32_t len)
{
    uint8_t *dst = buf;
    uint32_t size = sav_size();
    if (!sav_open || off > size || len > size - off)
        return false;
    while (len)
    {
        uint32_t skip = off % SD_BLOCK;
        uint32_t n = len < SD_BUF_SIZE - skip ? len : SD_BUF_SIZE - skip;
        if (!sav_io(SD_CTL_READ, off / SD_BLOCK, (skip + n + SD_BLOCK - 1) / SD_BLOCK))
            return false;
        sav_buf_get(skip, dst, n);
        dst += n;
        off += n;
        len -= n;
    }
    return true;
}

bool sav_back_write(uint32_t off, const void *buf, uint32_t len)
{
    const uint8_t *src = buf;
    if (!sav_open)
        return false;
    uint32_t size = sav_size();
    if (off + len > size)
    {
        if (!sav_grow(size, off, src, len))
            return false;
        uint32_t from = size / SD_BLOCK * SD_BLOCK;
        if (off >= from)
            return true;
        len = from - off;
        size = sav_size();
    }
    return sav_put(size, off, src, len);
}

/* Main opens the .sav O_SYNC, so a write is on the card when Main has
 * served it. */
bool sav_back_sync(void)
{
    return sav_open;
}

sav_kept_t sav_back_kept(void)
{
    return SAV_KEPT;
}

/* Nothing over the slot truncates the file. */
bool sav_back_truncate(uint32_t size)
{
    (void)size;
    return false;
}

/* A file keeps the sectors the volume freed. */
void sav_back_drop(uint32_t off, uint32_t len)
{
    (void)off;
    (void)len;
}

void sav_back_close(void)
{
    sav_open = false;
}

/* Nothing over the slot removes the file, so what landed of a create that
 * failed stays, within SD_SIZE, and the next create writes over it. */
void sav_back_remove(void)
{
    sav_back_close();
}
