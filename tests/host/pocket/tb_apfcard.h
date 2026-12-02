/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The Pocket's host's side of the data slot file commands, the card that
 * the whole-core tests serve them from. Each test moves the bytes over the
 * bridge itself and hands the command here. Where each rule comes from:
 * - The commands, their parameters and result codes: Analogue's docs,
 *   https://www.analogue.co/developer/docs/openfpga/host-target-commands,
 *   and the handshake and the structs: Analogue's template,
 *   core_bridge_cmd.v in vendor/openfpga.
 * - Everything else: measured over the link monitor on the owner's Pocket,
 *   OS 2.6, 2026-11-29 (src/host/pocket/README.md, "What the host's file
 *   commands do"):
 *   - Open File of a path without a leading '/' is 4, malformed. With no
 *     flags, a missing file is 3, not found.
 *   - Create and resize (flags 3) of a missing file in a folder that is
 *     there makes it, size bytes long, and is 1. Into a folder that is not
 *     there it is 1 too, and makes nothing: the size table says 0, the
 *     slot is bound to no file, and a reopen is 3. Flags 3 on a file that
 *     is there resizes it, and flags 1 alone on one is 0. The create bit
 *     alone on a missing file is 1 and makes nothing.
 *   - The resize bit alone (flags 2) on a missing file is 3.
 *   - A resize puts nothing in the bytes it adds. Grown back after a
 *     shrink, a file holds what it held there before; a new file holds the
 *     card's old bytes, neither zeros nor anything written. The model
 *     gives STALE for those, and the old bytes after a shrink.
 *   - The size table follows every open and resize exactly. A Slot Write
 *     leaves it as it was.
 *   - A Slot Write that starts past the end of the file lands at its end.
 *   - A Slot Read wholly past the end is 2; one that straddles it is 0.
 *     The model gives STALE for its bytes past the end.
 *   - A Slot Read or Slot Write on a slot bound to a create that made
 *     nothing is 2.
 *   - Get File after an Open File gives the path opened.
 *   - No command answered 7.
 * - A Slot Read or Slot Write of a slot bound to nothing at all: not
 *   known, and the firmware has no reason to send one. The model counts
 *   it as stray and answers 1.
 * - Flush, 0x0188: no reply, measured on the owner's Pocket; the core never
 *   sends it.
 * - A Slot Write that fails, as on a card that is full or pulled: the
 *   test picks one, fail_write, and the model answers it 2 and writes
 *   nothing. An Open File that fails likewise, fail_open, answered 2 with
 *   nothing opened or resized. What the host answers then is not
 *   measured.
 * - Reads served while a Memory is written: not modelled. A community
 *   PlayStation core, https://github.com/GuardianSoul/openfpga-PlayStation,
 *   reports the Pocket serves none then. */

#ifndef _TESTS_HOST_POCKET_TB_APFCARD_H_
#define _TESTS_HOST_POCKET_TB_APFCARD_H_

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#define TB_APF_SLOTS 16

struct tb_apfcard
{
    /* The byte the model gives for what a resize added: none that a
     * program or a FAT volume here writes. */
    static constexpr uint8_t STALE = 0xA5;

    std::map<std::string, std::vector<uint8_t>> files;
    /* The bytes past its end that a file held before it shrank, which it
     * holds again where it grows back over them. */
    std::map<std::string, std::vector<uint8_t>> ghosts;
    /* 1 for each byte of a file that a resize added and nothing has
     * written since: the card's old bytes, or a shrunk file's. A file a
     * test put on the card has none until a resize. */
    std::map<std::string, std::vector<uint8_t>> stale;
    std::set<std::string> dirs = {"/", "/Assets", "/Assets/rp6502",
                                  "/Assets/rp6502/common", "/Saves",
                                  "/Saves/rp6502", "/Saves/rp6502/common"};
    /* What each slot is bound to: a file, the path of a create that made
     * nothing (phantom), or nothing. */
    std::string bound[TB_APF_SLOTS];
    bool phantom[TB_APF_SLOTS] = {};
    /* The size table's length of each slot. */
    uint32_t size[TB_APF_SLOTS] = {};
    /* The commands served, the resizes among the opens, and the stray ones. */
    int opens = 0, resizes = 0, reads = 0, writes = 0, getfiles = 0, stray = 0;
    /* The size of every resize, in order. */
    std::vector<uint32_t> resized;
    /* The Slot Write, counted from 1 by writes, that fails; 0 for none.
     * The Open File, counted from 1 by opens, likewise. */
    int fail_write = 0;
    int fail_open = 0;

    template <typename S> void io(S &s)
    {
        tb_snap_io(s, files);
        tb_snap_io(s, ghosts);
        tb_snap_io(s, stale);
        tb_snap_io(s, dirs);
        tb_snap_io(s, bound);
        tb_snap_io(s, phantom);
        tb_snap_io(s, size);
        tb_snap_io(s, opens);
        tb_snap_io(s, resizes);
        tb_snap_io(s, reads);
        tb_snap_io(s, writes);
        tb_snap_io(s, getfiles);
        tb_snap_io(s, stray);
        tb_snap_io(s, resized);
        tb_snap_io(s, fail_write);
        tb_snap_io(s, fail_open);
    }

    /* A fresh configuration of the core: every slot bound to nothing, as a
     * deferload slot is until an Open File, and nothing counted. */
    void power_on()
    {
        for (uint32_t i = 0; i < TB_APF_SLOTS; i++)
        {
            bound[i].clear();
            phantom[i] = false;
            size[i] = 0;
        }
        opens = resizes = reads = writes = getfiles = stray = 0;
        resized.clear();
    }

    /* A slot bound to a ROM file by the host at boot. */
    void bind(uint32_t slot, const std::string &path)
    {
        bound[slot] = path;
        phantom[slot] = false;
        size[slot] = (uint32_t)files[path].size();
    }

    /* Open File, the 264-byte parameter struct as the host reads it: the
     * path, then the flags and the size, each a whole bridge word. */
    int open(uint32_t slot, const uint8_t *param)
    {
        std::string path((const char *)param, strnlen((const char *)param, 256));
        uint32_t flags = word(param + 256), want = word(param + 260);
        opens++;
        if (opens == fail_open)
            return 2;
        if (slot >= TB_APF_SLOTS || path.empty() || path[0] != '/')
            return 4;
        std::string parent = path.substr(0, path.rfind('/'));
        if (parent.empty())
            parent = "/";
        auto it = files.find(path);
        int rc = 0;
        if (it == files.end())
        {
            if (!(flags & 1))
                return 3;
            if (!(flags & 2))
                return 1;
            rc = 1;
            if (!dirs.count(parent))
            {
                bound[slot] = path;
                phantom[slot] = true;
                size[slot] = 0;
                return rc;
            }
            it = files.emplace(path, std::vector<uint8_t>()).first;
            ghosts.erase(path);
            stale.erase(path);
        }
        if (flags & 2)
            resize(it->first, it->second, want);
        bound[slot] = path;
        phantom[slot] = false;
        size[slot] = (uint32_t)it->second.size();
        return rc;
    }

    /* Slot Read: len bytes at off into out. */
    int read(uint32_t slot, uint32_t off, uint32_t len, std::vector<uint8_t> &out)
    {
        reads++;
        out.assign(len, STALE);
        std::vector<uint8_t> *f = file(slot);
        if (!f)
            return slot < TB_APF_SLOTS && phantom[slot] ? 2 : (stray++, 1);
        if (off >= f->size())
            return 2;
        for (uint32_t i = 0; i < len && off + i < f->size(); i++)
            out[i] = (*f)[off + i];
        return 0;
    }

    /* Slot Write of data at off. */
    int write(uint32_t slot, uint32_t off, const std::vector<uint8_t> &data)
    {
        writes++;
        if (writes == fail_write)
            return 2;
        std::vector<uint8_t> *f = file(slot);
        if (!f)
            return slot < TB_APF_SLOTS && phantom[slot] ? 2 : (stray++, 1);
        if (off > f->size())
            off = (uint32_t)f->size();
        if (f->size() < off + data.size())
        {
            /* The bytes the write adds are past the old end, where what
             * a shrink left is now written over. */
            std::vector<uint8_t> &ghost = ghosts[bound[slot]];
            size_t added = off + data.size() - f->size();
            ghost.erase(ghost.begin(), ghost.begin() + std::min(added, ghost.size()));
            f->resize(off + data.size());
        }
        std::copy(data.begin(), data.end(), f->begin() + off);
        std::vector<uint8_t> &mask = stale_of(bound[slot], f->size());
        std::fill(mask.begin() + off, mask.begin() + off + data.size(), 0);
        return 0;
    }

    /* Get File: the path the slot was last opened with. */
    std::string getfile(uint32_t slot)
    {
        getfiles++;
        return slot < TB_APF_SLOTS ? bound[slot] : std::string();
    }

    /* How many of path's bytes hold what a resize left there. */
    size_t stale_bytes(const std::string &path)
    {
        auto it = files.find(path);
        if (it == files.end())
            return 0;
        return count(stale_of(path, it->second.size()), 1);
    }

    /* How many of the file's bytes are b. */
    static size_t count(const std::vector<uint8_t> &f, uint8_t b)
    {
        size_t n = 0;
        for (uint8_t c : f)
            n += c == b;
        return n;
    }

private:
    static uint32_t word(const uint8_t *p)
    {
        return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    }

    std::vector<uint8_t> *file(uint32_t slot)
    {
        if (slot >= TB_APF_SLOTS || bound[slot].empty() || phantom[slot])
            return nullptr;
        auto it = files.find(bound[slot]);
        return it == files.end() ? nullptr : &it->second;
    }

    /* path's mask, as long as its file. */
    std::vector<uint8_t> &stale_of(const std::string &path, size_t size)
    {
        std::vector<uint8_t> &mask = stale[path];
        mask.resize(size, 0);
        return mask;
    }

    void resize(const std::string &path, std::vector<uint8_t> &f, uint32_t want)
    {
        resizes++;
        resized.push_back(want);
        std::vector<uint8_t> &mask = stale_of(path, f.size());
        mask.resize(want, 1);
        std::vector<uint8_t> &ghost = ghosts[path];
        if (want < f.size())
        {
            /* What the shrink cuts off is what a grow brings back. */
            std::vector<uint8_t> cut(f.begin() + want, f.end());
            cut.insert(cut.end(), ghost.begin(), ghost.end());
            ghost = cut;
            f.resize(want);
            return;
        }
        uint32_t from = (uint32_t)f.size();
        f.resize(want, STALE);
        for (uint32_t i = from; i < want && i - from < ghost.size(); i++)
            f[i] = ghost[i - from];
        if (ghost.size() > want - from)
            ghost.erase(ghost.begin(), ghost.begin() + (want - from));
        else
            ghost.clear();
    }
};

#endif /* _TESTS_HOST_POCKET_TB_APFCARD_H_ */
