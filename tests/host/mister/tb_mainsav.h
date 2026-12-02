/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* Main_MiSTer's side of hps_io's SD slot 0 with a save mounted on it, the
 * .sav the whole-core tests serve the core's block requests from. The test
 * moves the words over hps_io itself and hands each request here. Every
 * rule is Main's own, read from Main_MiSTer master, user_io.cpp's
 * user_io_file_mount and user_io_poll, 2026-11-29 (src/host/mister
 * README.md, The save), for a save mounted with pre = 1, so the file may
 * grow, at 512-byte blocks:
 * - Mounted with no file, the slot's size is 0 and it is writable. A write
 *   of block 0 makes the file, holding exactly that request's bytes, and
 *   one of any other block is dropped. A create that fails, which a test
 *   picks with create_fails, makes nothing, and the next write of block 0
 *   tries again.
 * - A write lands only if its block is at or below floor(size / 512),
 *   size being the file's bytes now; past that it is dropped, and the core
 *   still gets its ack. One that lands runs on past the end of the file
 *   and grows it. A card that fills writes less: the test sets cap, the
 *   most bytes the file can reach, and the file keeps what fits, or sets
 *   fill_in_lone, for a card that fills FILL_IN_LONE bytes into the first
 *   one-block write that grows the file.
 * - A write's bytes come into the same buffer a read is served from, at
 *   its start, over what it held.
 * - A read is served from Main's 16 KiB buffer. A request outside what the
 *   buffer holds fills it with 16 KiB of the file from its block, and one
 *   at or past the end of the file is zeros, or 0xFF while the file is
 *   still to be made; the bytes of a short fill past the end of the file
 *   are what the buffer held before. A request that ends at the buffer's
 *   end refills it from the next block, as Main reads ahead. Every write,
 *   and every mount, forgets what the buffer holds, but not its bytes.
 * - Nothing truncates or removes the file.
 * test_msav serves sw/sav.c from it on the host, and test_mister the
 * whole core, whose snapshots take its state with io (tests/bench
 * tb_snap.h). */

#ifndef _TESTS_HOST_MISTER_TB_MAINSAV_H_
#define _TESTS_HOST_MISTER_TB_MAINSAV_H_

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

struct tb_mainsav
{
    static constexpr uint32_t BLOCK = 512;
    static constexpr uint32_t BUF = 16384;

    /* The file, when there is one, and whether one is to be made at the
     * first write of block 0. */
    bool exists = false;
    bool to_make = true;
    bool readonly = false;
    std::vector<uint8_t> file;
    /* The most bytes the card lets the file hold. */
    uint64_t cap = UINT64_MAX;
    static constexpr uint64_t FILL_IN_LONE = 100;
    bool fill_in_lone = false;
    bool create_fails = false;

    std::vector<uint8_t> buf = std::vector<uint8_t>(BUF, 0);
    int64_t buf_lba = -1;

    /* What the core asked for. */
    long writes = 0, reads = 0;
    long dropped = 0;      /* writes past the last block */
    long cut = 0;          /* writes the card kept less of */
    long appends = 0;      /* writes that grew the file */
    long past_end = 0;     /* reads that start at or past the end */
    long first_append = -1; /* the block of the first write that grew it */
    long max_blocks = 0;

    template <typename S> void io(S &s)
    {
        tb_snap_io(s, exists);
        tb_snap_io(s, to_make);
        tb_snap_io(s, readonly);
        tb_snap_io(s, file);
        tb_snap_io(s, cap);
        tb_snap_io(s, fill_in_lone);
        tb_snap_io(s, create_fails);
        tb_snap_io(s, buf);
        tb_snap_io(s, buf_lba);
        tb_snap_io(s, writes);
        tb_snap_io(s, reads);
        tb_snap_io(s, dropped);
        tb_snap_io(s, cut);
        tb_snap_io(s, appends);
        tb_snap_io(s, past_end);
        tb_snap_io(s, first_append);
        tb_snap_io(s, max_blocks);
    }

    /* The slot as a mount finds it: no file, to be made at the first
     * write. */
    void none()
    {
        exists = false;
        to_make = true;
        readonly = false;
        file.clear();
    }

    /* A file of these bytes. */
    void with(const std::vector<uint8_t> &bytes, bool ro = false)
    {
        exists = true;
        to_make = false;
        readonly = ro;
        file = bytes;
    }

    /* The size the mount sends, img_size. */
    uint64_t mount()
    {
        buf_lba = -1;
        return exists ? file.size() : 0;
    }

    void land(uint64_t at, const uint8_t *src, size_t n)
    {
        size_t keep = at >= cap ? 0 : (size_t)std::min<uint64_t>(n, cap - at);
        if (keep < n)
            cut++;
        if (at + keep > file.size())
        {
            if (!keep)
                return;
            if (first_append < 0)
                first_append = (long)(at / BLOCK);
            appends++;
            file.resize(at + keep);
        }
        memcpy(file.data() + at, src, keep);
    }

    void write(uint32_t lba, const std::vector<uint8_t> &data)
    {
        writes++;
        max_blocks = std::max<long>(max_blocks, (long)(data.size() / BLOCK));
        buf_lba = -1;
        std::copy(data.begin(), data.end(), buf.begin());
        if (!exists && to_make && lba == 0)
        {
            if (create_fails)
                return;
            exists = true;
            to_make = false;
            file.clear();
            land(0, data.data(), data.size());
            return;
        }
        uint64_t last = (exists ? file.size() : 0) / BLOCK;
        if (!exists || lba > last)
        {
            dropped++;
            return;
        }
        uint64_t at = (uint64_t)lba * BLOCK;
        if (fill_in_lone && data.size() == BLOCK && at + BLOCK > file.size())
        {
            fill_in_lone = false;
            cap = at + FILL_IN_LONE;
        }
        land((uint64_t)lba * BLOCK, data.data(), data.size());
    }

    /* Fills the buffer from block lba, true when the file had a byte
     * there. */
    bool fill(uint64_t lba)
    {
        uint64_t at = lba * BLOCK;
        if (!exists || at >= file.size())
            return false;
        size_t n = (size_t)std::min<uint64_t>(BUF, file.size() - at);
        memcpy(buf.data(), file.data() + at, n);
        return true;
    }

    std::vector<uint8_t> read(uint32_t lba, uint32_t blocks)
    {
        reads++;
        max_blocks = std::max<long>(max_blocks, (long)blocks);
        if ((uint64_t)lba * BLOCK >= (exists ? file.size() : 0))
            past_end++;
        uint32_t n = BUF / BLOCK;
        size_t offset = 0;
        bool done = false;
        if (buf_lba < 0 || lba < buf_lba || lba + blocks - buf_lba > n)
        {
            buf_lba = -1;
            if (fill(lba))
            {
                done = true;
                buf_lba = lba;
            }
            else
                std::fill(buf.begin(), buf.end(), to_make ? 0xFF : 0x00);
        }
        else
        {
            offset = (size_t)(lba - buf_lba) * BLOCK;
            done = true;
        }
        std::vector<uint8_t> out(buf.begin() + offset,
                                 buf.begin() + offset + blocks * BLOCK);
        if (to_make)
            buf_lba = -1;
        else if (done && lba + blocks - buf_lba == n)
        {
            lba += blocks;
            if (fill(lba))
                buf_lba = lba;
            else
            {
                std::fill(buf.begin(), buf.end(), 0);
                buf_lba = -1;
            }
        }
        return out;
    }
};

#endif /* _TESTS_HOST_MISTER_TB_MAINSAV_H_ */
