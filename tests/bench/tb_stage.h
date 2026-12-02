/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_FPGA_TB_STAGE_H_
#define _TESTS_FPGA_TB_STAGE_H_

/* The staging store as the Pocket lays it out, from the map the
 * firmware and the hardware are generated from: the soft CPU's memory,
 * fpga_mem.h's MEM_MAX bytes at POCKET_MEM_BRIDGE, its ROM block first,
 * where the host loads the firmware, and the ROM slot at
 * POCKET_ROM_BRIDGE (pocket_version.h). */
#include "fpga_mem.h"
#include "pocket_version.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static const std::vector<uint8_t> &tb_stage_load(const char *path,
                                                 std::vector<uint8_t> &v)
{
    if (!v.empty())
        return v;
    FILE *f = fopen(path, "rb");
    if (!f)
        return v;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        v.insert(v.end(), buf, buf + n);
    fclose(f);
    return v;
}

/* Puts bytes straight into an SDRAM model's memory, which holds two bytes
 * a word with the even byte low. Streaming them over the bridge costs
 * about ten clk_74a cycles a byte. */
template <typename Mem>
static void tb_stage_poke(Mem &mem, uint32_t base,
                          const std::vector<uint8_t> &v)
{
    for (size_t i = 0; i < v.size(); i += 2)
    {
        uint8_t hi = i + 1 < v.size() ? v[i + 1] : 0;
        mem[(base + i) >> 1] = (uint16_t)(v[i] | (hi << 8));
    }
}

/* The firmware image, or nothing when the file is missing or is larger
 * than the ROM block. */
static std::vector<uint8_t> tb_stage_firmware(const char *path)
{
    std::vector<uint8_t> v;
    tb_stage_load(path, v);
    if (v.size() > MEM_ROM_MAX)
        v.clear();
    return v;
}

/* Loads the firmware where the host would, without the bridge. */
template <typename Mem>
static bool tb_stage_poke_firmware(Mem &mem, const char *path)
{
    std::vector<uint8_t> v = tb_stage_firmware(path);
    tb_stage_poke(mem, POCKET_MEM_BRIDGE, v);
    return !v.empty();
}

/* The store, the Pocket's whole SDRAM, flat. An address past it wraps,
 * as pocket_stage drops the bits above the SDRAM's. It is allocated
 * zeroed at its first use after each clear, so the pages nothing touches
 * cost nothing. */
#define TB_STAGE_MASK (POCKET_SDRAM_BYTES - 1u)

struct tb_stage_t
{
    uint8_t *mem;
    const uint8_t *rom;
    size_t rom_size;
};

static tb_stage_t &tb_stage_state()
{
    static tb_stage_t st;
    return st;
}

static uint8_t *tb_stage_mem()
{
    tb_stage_t &st = tb_stage_state();
    if (!st.mem)
        st.mem = (uint8_t *)calloc(POCKET_SDRAM_BYTES, 1);
    return st.mem;
}

/* Empties the store, the ROM slot too. */
static void tb_stage_clear()
{
    tb_stage_t &st = tb_stage_state();
    free(st.mem);
    st = tb_stage_t{};
}

/* rom in the ROM slot of an otherwise empty store, as the host loads one.
 * The store is left alone while rom is the one already there. */
static void tb_stage_bind(const std::vector<uint8_t> &rom)
{
    tb_stage_t &st = tb_stage_state();
    if (st.mem && rom.data() == st.rom && rom.size() == st.rom_size)
        return;
    tb_stage_clear();
    size_t n = rom.size() < POCKET_ROM_MAX ? rom.size() : POCKET_ROM_MAX;
    if (n)
        memcpy(tb_stage_mem() + POCKET_ROM_BRIDGE, rom.data(), n);
    st.rom = rom.data();
    st.rom_size = rom.size();
}

static void tb_stage_write(uint32_t addr, uint8_t b)
{
    tb_stage_mem()[addr & TB_STAGE_MASK] = b;
}

static uint8_t tb_stage(uint32_t addr)
{
    return tb_stage_mem()[addr & TB_STAGE_MASK];
}

/* The machine takes the staging store a word at a time, the lowest
 * address in the low byte. */
static uint32_t tb_stage_word(uint32_t addr)
{
    addr &= ~3u;
    uint32_t w = 0;
    for (uint32_t i = 0; i < 4; i++)
        w |= (uint32_t)tb_stage(addr + i) << (8 * i);
    return w;
}

/* A write of the machine's, the bytes strb names of the word at addr,
 * the lowest address in the low byte. */
static void tb_stage_write_word(uint32_t addr, uint32_t data, uint32_t strb)
{
    addr &= ~3u;
    for (uint32_t i = 0; i < 4; i++)
        if (strb & (1u << i))
            tb_stage_write(addr + i, (uint8_t)(data >> (8 * i)));
}

/* What a platform shows while no access is pending, which the machine
 * must not use. */
#define TB_STAGE_IDLE 0xDEADBEEFu

/* Called before every clock. It takes the machine's write, if one is
 * pending, and shows the word a pending read wants. */
template <typename Dut> static void tb_stage_tick(Dut *dut)
{
    uint32_t at = dut->wiring_stage_addr;
    if (dut->wiring_stage_pend && dut->wiring_stage_we)
        tb_stage_write_word(at, dut->wiring_stage_wdata,
                            dut->wiring_stage_wstrb);
    dut->stage_word =
        dut->wiring_stage_pend ? tb_stage_word(at) : TB_STAGE_IDLE;
}

#endif /* _TESTS_FPGA_TB_STAGE_H_ */
