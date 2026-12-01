/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_RAM_H_
#define _TESTS_BENCH_TB_RAM_H_

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "tb_stage.h"

/* The soft CPU's memory as the machine sees it behind its line port, which
 * answers a line, the port's width, at a time. It is the memory of
 * tb_stage.h: the ROM block is the first TB_RAM_ROM bytes, which hold the
 * program and take no store, and the RAM block starts after it, at
 * mmio.h's MEM_RAM. The cache in soc.sv holds the newest copy of the lines
 * the soft CPU has stored to, so a program hands a test its results
 * through the staging store. */
#define TB_RAM_BYTES TB_STAGE_MEM_SIZE
#define TB_RAM_ROM TB_STAGE_MEM_ROM_SIZE

/* A line takes this many clocks, about what a host's memory takes. */
#define TB_RAM_WAIT 16

struct tb_ram_t
{
    uint8_t mem[TB_RAM_BYTES];
    int wait;
    bool done;
};

static tb_ram_t &tb_ram()
{
    static tb_ram_t ram;
    return ram;
}

static void tb_ram_clear()
{
    memset(tb_ram().mem, 0, TB_RAM_BYTES);
}

static void tb_ram_put(uint32_t w, uint32_t v)
{
    memcpy(tb_ram().mem + w * 4, &v, 4);
}

/* Loads an image of the ROM block, which is what the firmware image is:
 * boot.bin on the Pocket, boot.rom on the MiSTer. */
static bool tb_ram_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    tb_ram_clear();
    size_t n = fread(tb_ram().mem, 1, TB_RAM_ROM, f);
    bool whole = n < TB_RAM_ROM || fgetc(f) == EOF;
    fclose(f);
    return whole;
}

/* Called before every clock. It answers as a registered platform does:
 * line_done rises TB_RAM_WAIT clocks after the request shows and falls
 * the clock after the request does. A machine in reset has no request. */
template <typename Dut> static void tb_ram_tick(Dut *dut)
{
    tb_ram_t &ram = tb_ram();
    if (!dut->rst_n || !dut->wiring_line_pend)
    {
        ram.done = false;
        ram.wait = 0;
    }
    else if (!ram.done && ++ram.wait >= TB_RAM_WAIT)
    {
        const uint32_t bytes = sizeof dut->line_rdata;
        uint8_t *line = ram.mem + (uint32_t)dut->wiring_line_addr * bytes;
        if (dut->wiring_line_we)
            memcpy(line, dut->wiring_line_wdata.data(), bytes);
        else
            memcpy(dut->line_rdata.data(), line, bytes);
        ram.done = true;
    }
    dut->line_done = ram.done;
}

#endif /* _TESTS_BENCH_TB_RAM_H_ */
