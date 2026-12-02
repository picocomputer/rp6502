/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The Pocket's file host behind the firmware's host registers, enough to
 * boot a ROM, and the dock's controller words. Where its behaviour comes
 * from:
 * - The commands and their results: Analogue's docs,
 *   https://www.analogue.co/developer/docs/openfpga/host-target-commands
 * - Get File writing the whole response struct, and an empty name for an
 *   unbound slot: measured on a Pocket.
 * - Write failing: our choice, since no boot here writes.
 * - Flush, 0x0188: no reply, measured on the owner's Pocket; the core never
 *   sends it. */

#ifndef _TESTS_FPGA_TB_HOST_H_
#define _TESTS_FPGA_TB_HOST_H_

#include "pocket_version.h"
#include "tb_stage.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

/* The ROM's data slot, src/host/pocket/gen/version.py's SLOT_ROM. */
#define TB_HOST_SLOT_ROM 0u

#define TB_HOST_GETFILE_STRUCT 256u

/* The firmware writes Open File's parameter struct through the file window
 * at 0x1000: a 256-byte path, then the flags and size words. */
#define TB_HOST_FILE_WIN 0x1000u
#define TB_HOST_OPEN_NAME 256u

/* The savestate's control register, which this host never asks for a
 * save or a load through and whose bridge has no writes queued, and the
 * register layout the firmware reads before anything else. */
#define TB_HOST_SST_CTL 0x20000u
#define TB_HOST_SST_WQ_EMPTY 0x08u
#define TB_HOST_VER_REG 0x30000u

/* The controllers' key, joystick and trigger words, at 0x10040 + 12 * slot
 * in the settings block. */
#define TB_HOST_CONT 0x10040u
#define TB_HOST_CONT_SLOTS 4u

class tb_host
{
public:
    void bind(const std::vector<uint8_t> &rom)
    {
        if (rom.data() == data_ && rom.size() == size_)
            return;
        data_ = rom.data();
        size_ = rom.size();
        tb_stage_bind(rom);
    }

    template <class DUT> void tick(DUT *dut)
    {
        if (dut->wiring_host_stb && dut->wiring_host_we)
            write(dut->wiring_host_addr & 0x0FFFFFFFu, dut->wiring_host_wdata);
        dut->host_rdata = read(dut->wiring_host_addr & 0x0FFFFFFFu);
    }

    /* A controller slot's words as APF sends them. */
    void set_cont(uint32_t slot, uint32_t key, uint32_t joy, uint16_t trig)
    {
        cont_[slot][0] = key;
        cont_[slot][1] = joy;
        cont_[slot][2] = trig;
    }

private:
    const uint8_t *data_ = nullptr;
    size_t size_ = 0;
    std::string name_ = "/Assets/rp6502/common/test.rp6502";
    uint32_t id_ = 0, off_ = 0, len_ = 0, bridge_ = 0, result_ = 0;
    uint32_t err_ = 0;
    uint8_t open_name_[TB_HOST_OPEN_NAME] = {};
    uint32_t cont_[TB_HOST_CONT_SLOTS][3] = {};

    uint32_t slot_size(uint32_t slot) const
    {
        return slot == TB_HOST_SLOT_ROM ? (uint32_t)size_ : 0;
    }

    const uint8_t *slot_data(uint32_t slot, uint32_t *size) const
    {
        if (slot == TB_HOST_SLOT_ROM)
        {
            *size = (uint32_t)size_;
            return data_;
        }
        *size = 0;
        return nullptr;
    }

    void write(uint32_t addr, uint32_t data)
    {
        switch (addr)
        {
        case 0x00: id_ = data; break;
        case 0x04: off_ = data; break;
        case 0x08: len_ = data; break;
        case 0x0C: bridge_ = data; break;
        case 0x10: command(data & 7u); break;
        default:
            /* fs_win_put packs the path into each word high byte first. */
            if (addr >= TB_HOST_FILE_WIN
                && addr < TB_HOST_FILE_WIN + TB_HOST_OPEN_NAME)
                for (uint32_t i = 0; i < 4; i++)
                    open_name_[addr - TB_HOST_FILE_WIN + i] =
                        (uint8_t)(data >> (24 - 8 * i));
            break;
        }
    }

    std::string open_name() const
    {
        size_t n = 0;
        while (n < TB_HOST_OPEN_NAME && open_name_[n])
            n++;
        return std::string((const char *)open_name_, n);
    }

    uint32_t read(uint32_t addr) const
    {
        if (addr == 0x10)
            return err_ << 1; /* the busy and drain bits are never set */
        if (addr == 0x14)
            return result_;
        if (addr == TB_HOST_SST_CTL)
            return TB_HOST_SST_WQ_EMPTY;
        if (addr == TB_HOST_VER_REG)
            return POCKET_REG_VERSION;
        if (addr >= TB_HOST_CONT
            && addr < TB_HOST_CONT + TB_HOST_CONT_SLOTS * 12u)
        {
            uint32_t w = (addr - TB_HOST_CONT) / 4u;
            return cont_[w / 3u][w % 3u];
        }
        return 0;
    }

    void command(uint32_t op)
    {
        err_ = 0;
        switch (op)
        {
        case 4: /* DT: word 2n is slot n's id and word 2n+1 is its size */
            result_ = (id_ & 1) ? slot_size(id_ >> 1) : (id_ >> 1);
            break;
        case 1: /* READ */
        {
            uint32_t size;
            const uint8_t *p = slot_data(id_, &size);
            if (!p || off_ > size)
            {
                err_ = 5;
                break;
            }
            uint32_t n = size - off_;
            if (n > len_)
                n = len_;
            for (uint32_t i = 0; i < n; i++)
                tb_stage_write(bridge_ + i, p[off_ + i]);
            break;
        }
        case 5: /* GETFILE */
        {
            /* The whole 256-byte response struct at bridge_ is written on
             * every Get File because the Pocket does the same. Measurements
             * on the device show that a Get File on a bound slot leaves its
             * path in the struct, and a Get File on an unbound slot
             * immediately after leaves an empty name there, so an empty
             * name means an unbound slot. */
            const std::string &s = (id_ == TB_HOST_SLOT_ROM) ? name_
                                                             : empty_;
            for (size_t i = 0; i < TB_HOST_GETFILE_STRUCT; i++)
                tb_stage_write(bridge_ + (uint32_t)i,
                               i < s.size() ? (uint8_t)s[i] : 0);
            break;
        }
        case 3: /* OPEN */
            err_ = (id_ == TB_HOST_SLOT_ROM && open_name() == name_) ? 0 : 3;
            break;
        default: /* WRITE */
            err_ = 5;
            break;
        }
    }

    static const std::string empty_;
};

const std::string tb_host::empty_;

/* The one host a test's machine talks to. */
static inline tb_host &tb_host_get()
{
    static tb_host host;
    return host;
}

template <class DUT>
static void tb_host_tick(DUT *dut, const std::vector<uint8_t> &rom)
{
    tb_host &host = tb_host_get();
    host.bind(rom);
    host.tick(dut);
}

#endif /* _TESTS_FPGA_TB_HOST_H_ */
