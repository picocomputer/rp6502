/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* Main_MiSTer's side of the savestates, the four slots of the DDR3 that
 * CONF_STR's SS<base>:<size> gives Main, and the DDR3's port to them, as
 * the whole-core tests serve it. Every rule of Main's is its own, read
 * from Main_MiSTer master, user_io.cpp's parse_config and process_ss,
 * 2026-11-29 (src/host/mister README.md, Savestates):
 * - Slot n is SLOT bytes at BASE + n * SLOT. Main's part starts at the
 *   first Load ROM, an FS entry's file: before the file's data, each slot
 *   is zeroed, filled from savestates/RP6502/<rom>_<n+1>.ss when there is
 *   one, the first from <rom>.ss when there is no <rom>_1.ss, and its word
 *   0 set to all ones, which is what Main last saw of it. <rom> is the
 *   file's name less its last extension.
 * - From then on, about once a second, Main reads each slot's word 0, a
 *   counter, and word 1, a size in 32-bit words. A counter that differs
 *   from what it last saw is seen, and when the size is not 0 and the
 *   header and that many words fit the slot, the file is written with
 *   them, its old contents gone. Main tells the core nothing.
 * The file system the files are on is files, by name. The port is sys_top's
 * DDRAM, an Avalon slave on the HPS's bridge, a 64-bit word at each
 * address of the physical byte address over 8, with a byte enable for
 * each of its bytes: it holds each request WAIT clocks with waitrequest,
 * and answers a read READ_LAG clocks after it takes it, with
 * readdatavalid. The tests run Main's poll every POLL clocks, far more
 * often than Main does, which changes nothing the core can see but the
 * pace. The DDR3 the core reaches beside the slots is the debug
 * console's, DCON_MAX bytes at DCON_BASE, which a tool on MiSTer's Linux
 * reads and writes as the test does dcon. */

#ifndef _TESTS_HOST_MISTER_TB_MAINSS_H_
#define _TESTS_HOST_MISTER_TB_MAINSS_H_

#include "mister_version.h"
#include "tb_snap.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

struct tb_mainss
{
    static constexpr uint32_t BASE = MISTER_SS_BASE;
    static constexpr uint32_t SLOT = MISTER_SS_SLOT;
    static constexpr uint32_t SLOTS = 4;
    static constexpr uint32_t WORDS = SLOT / 8;
    static constexpr int WAIT = 2;
    static constexpr int READ_LAG = 5;
    static constexpr long POLL = 200000;
    static constexpr uint32_t DCON_BASE = MISTER_DCON_BASE;
    static constexpr uint32_t DCON_MAX = MISTER_DCON_MAX;

    /* The slots, and what Main last saw of each one's counter. The rom is
     * empty until the first Load ROM, before which Main does nothing. */
    std::vector<uint64_t> mem = std::vector<uint64_t>(SLOTS * WORDS, 0);
    std::vector<uint32_t> seen = std::vector<uint32_t>(SLOTS, 0);
    std::string rom;
    long poll_in = POLL;

    /* The debug console's block, which no Load ROM touches. */
    std::vector<uint8_t> dcon = std::vector<uint8_t>(DCON_MAX, 0);

    /* savestates/RP6502/ on the card. */
    std::vector<std::string> names;
    std::vector<std::vector<uint8_t>> files;

    /* The port. */
    int waited = 0;
    int lag = 0;
    uint64_t answer = 0;

    /* What the core and Main did. */
    long written = 0;    /* files Main wrote */
    long outside = 0;    /* requests at an address outside the slots */
    long reads = 0, writes = 0;
    long dcon_reads = 0, dcon_writes = 0;
    long partial = 0;    /* slot writes not of every byte */

    template <typename S> void io(S &s)
    {
        tb_snap_io(s, mem);
        tb_snap_io(s, seen);
        tb_snap_io(s, rom);
        tb_snap_io(s, poll_in);
        tb_snap_io(s, dcon);
        tb_snap_io(s, names);
        tb_snap_io(s, files);
        tb_snap_io(s, waited);
        tb_snap_io(s, lag);
        tb_snap_io(s, answer);
        tb_snap_io(s, written);
        tb_snap_io(s, outside);
        tb_snap_io(s, reads);
        tb_snap_io(s, writes);
        tb_snap_io(s, dcon_reads);
        tb_snap_io(s, dcon_writes);
        tb_snap_io(s, partial);
    }

    /* The file of that name, or null. */
    const std::vector<uint8_t> *file(const std::string &name) const
    {
        for (size_t i = 0; i < names.size(); i++)
            if (names[i] == name)
                return &files[i];
        return nullptr;
    }

    void put(const std::string &name, const std::vector<uint8_t> &bytes)
    {
        for (size_t i = 0; i < names.size(); i++)
            if (names[i] == name)
            {
                files[i] = bytes;
                return;
            }
        names.push_back(name);
        files.push_back(bytes);
    }

    /* The name of slot n's file (0 to 3), for the ROM file rom_file. */
    static std::string name_of(const std::string &rom_file, uint32_t n)
    {
        std::string base = rom_file.substr(0, rom_file.rfind('.'));
        return base + "_" + std::to_string(n + 1) + ".ss";
    }

    uint32_t word0(uint32_t n) const { return (uint32_t)mem[n * WORDS]; }
    uint32_t word1(uint32_t n) const { return (uint32_t)(mem[n * WORDS] >> 32); }

    /* The bytes of slot n from byte at, len of them. */
    std::vector<uint8_t> bytes(uint32_t n, size_t at, size_t len) const
    {
        std::vector<uint8_t> out(len);
        memcpy(out.data(), (const uint8_t *)mem.data() + (size_t)n * SLOT + at,
               len);
        return out;
    }

    /* A Load ROM of rom_file: process_ss before its data. */
    void load_rom(const std::string &rom_file)
    {
        rom = rom_file;
        std::string base = rom_file.substr(0, rom_file.rfind('.'));
        for (uint32_t n = 0; n < SLOTS; n++)
        {
            uint8_t *slot = (uint8_t *)mem.data() + (size_t)n * SLOT;
            memset(slot, 0, SLOT);
            seen[n] = UINT32_MAX;
            const std::vector<uint8_t> *f = file(name_of(rom_file, n));
            if (!f && n == 0)
                f = file(base + ".ss");
            if (f)
                memcpy(slot, f->data(), std::min<size_t>(f->size(), SLOT));
            mem[n * WORDS] |= 0xFFFFFFFFull;
        }
        poll_in = POLL;
    }

    /* Main's poll, from its loop. */
    void poll()
    {
        if (rom.empty() || --poll_in > 0)
            return;
        poll_in = POLL;
        for (uint32_t n = 0; n < SLOTS; n++)
        {
            uint32_t count = word0(n), size = word1(n);
            if (count == seen[n])
                continue;
            seen[n] = count;
            if (size && ((uint64_t)size + 2) * 4 <= SLOT)
            {
                put(name_of(rom, n), bytes(n, 0, ((size_t)size + 2) * 4));
                written++;
            }
        }
    }

    /* The port's inputs for the next clock, from the core's outputs now:
     * a request is held WAIT clocks and taken on the clock waitrequest is
     * low, and a read's word comes READ_LAG clocks after. A write writes
     * the bytes be names. */
    void step(uint32_t addr, uint64_t din, uint8_t be, bool rd, bool we,
              bool &busy, uint64_t &dout, bool &ready)
    {
        ready = false;
        if (lag > 0 && --lag == 0)
        {
            ready = true;
            dout = answer;
        }
        busy = false;
        if (!rd && !we)
            return;
        if (waited < WAIT)
        {
            busy = true;
            waited++;
            return;
        }
        waited = 0;
        uint64_t at = (uint64_t)addr - BASE / 8;
        bool in = at < (uint64_t)SLOTS * WORDS;
        uint64_t dat = (uint64_t)addr - DCON_BASE / 8;
        bool in_dcon = dat < DCON_MAX / 8;
        if (!in && !in_dcon)
            outside++;
        uint8_t *word = in ? (uint8_t *)&mem[at]
                        : in_dcon ? &dcon[dat * 8]
                                  : nullptr;
        if (we)
        {
            if (in_dcon)
                dcon_writes++;
            else
                writes++;
            if (in && be != 0xFF)
                partial++;
            for (int i = 0; word && i < 8; i++)
                if (be >> i & 1)
                    word[i] = (uint8_t)(din >> (8 * i));
        }
        else
        {
            if (in_dcon)
                dcon_reads++;
            else
                reads++;
            answer = 0;
            for (int i = 0; word && i < 8; i++)
                answer |= (uint64_t)word[i] << (8 * i);
            lag = READ_LAG;
        }
    }

    /* A word of the debug console's block, as the tool reads and writes
     * it. */
    uint32_t dcon_word(uint32_t off) const
    {
        uint32_t v;
        memcpy(&v, &dcon[off], 4);
        return v;
    }
    void dcon_set(uint32_t off, uint32_t v) { memcpy(&dcon[off], &v, 4); }
};

#endif /* _TESTS_HOST_MISTER_TB_MAINSS_H_ */
