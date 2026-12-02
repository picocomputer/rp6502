/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _TESTS_BENCH_TB_MACHINE_H_
#define _TESTS_BENCH_TB_MACHINE_H_

#include "tb_ram.h"
#include "core/vga/pixel_format.h"
#include "tb_trace.h"

#include <cstdint>
#include <string>
#include <vector>

template <typename Dut> static void tb_clock(Dut *dut)
{
    tb_ram_tick(dut);
    dut->clk_sys = 1;
    dut->clk_a2 = 0;
    dut->eval();
    tb_trace(dut);
    /* XRAM's port clock rises twice in each machine clock, clear of both
     * of its edges, and clk_ph tells the port which rise is which. */
    dut->clk_sys = 0;
    dut->clk_ph = 0;
    dut->clk_a2 = 1;
    dut->eval();
    tb_trace(dut);
    dut->clk_a2 = 0;
    dut->eval();
    tb_trace(dut);
    dut->clk_ph = 1;
    dut->clk_a2 = 1;
    dut->eval();
    tb_trace(dut);
}

/* A model is finished and deleted with its trace closed first, which reads
 * it (tb_trace.h). */
template <typename Dut> static void tb_free(Dut *dut)
{
    tb_trace_close(dut);
    dut->final();
    delete dut;
}

/* The firmware is the soft CPU's ROM block. */
static bool tb_firmware(const char *path)
{
    return tb_ram_load(path);
}

template <typename Dut> static void tb_reset(Dut *dut)
{
    dut->rst_n = 0;
    for (int i = 0; i < 4; i++)
        tb_clock(dut);
    dut->rst_n = 1;
}

#ifdef SW_BIN
#include "tb_host.h"
#include "tb_quiet.h"
#include "tb_rom.h"
#include "tb_stage.h"

template <typename Dut>
static void tb_platform_clock(Dut *dut, const std::vector<uint8_t> &rom,
                              std::string *console)
{
    tb_host_tick(dut, rom);
    tb_stage_tick(dut, rom);
    tb_clock(dut);
    if (console && dut->wiring_tx_valid)
        console->push_back((char)dut->wiring_tx_data);
}

template <typename Dut, typename Each>
static bool tb_run(Dut *dut, const std::vector<uint8_t> &rom,
                   std::string *console, Each each)
{
    return tb_quiet(dut, [&] {
        tb_platform_clock(dut, rom, console);
        each();
    });
}

/* rom loaded into the running machine as the host loads one: its size in
 * the staging length, which the firmware takes as a request to start it,
 * and then run until the machine is quiet. rom stays the staging store's
 * until the next load. */
template <typename Dut, typename Each>
static bool tb_load_each(Dut *dut, const std::vector<uint8_t> &rom,
                         std::string *console, Each each)
{
    dut->rootp->wiring__DOT__soc__DOT__mmio_rom_len = (uint32_t)rom.size();
    return tb_run(dut, rom, console, each);
}

template <typename Dut>
static bool tb_load(Dut *dut, const std::vector<uint8_t> &rom,
                    std::string *console = nullptr)
{
    return tb_load_each(dut, rom, console, [] {});
}

template <typename Dut, typename Each>
static bool tb_boot_each(Dut *dut, const std::vector<uint8_t> &rom,
                         std::string *console, Each each)
{
    if (!tb_firmware(SW_BIN))
        return false;
    tb_reset(dut);
    return tb_load_each(dut, rom, console, each);
}

template <typename Dut>
static bool tb_boot(Dut *dut, const std::vector<uint8_t> &rom,
                    std::string *console = nullptr)
{
    return tb_boot_each(dut, rom, console, [] {});
}

/* The machine a forked case starts from (tb_fork.h): the firmware booted
 * with a program that stops at once, so each case loads its own ROM into
 * it with tb_load. */
template <typename Dut> static bool tb_boot_idle(Dut *dut)
{
    static const uint8_t stp = 0xDB;
    static const std::vector<uint8_t> rom = tb_rom_image(0x0200, &stp, 1);
    return tb_boot(dut, rom);
}

/* A frame is watched on the same clock as the boot, the host and the
 * staging store answering, because the firmware goes on reading the host's
 * registers after the 6502 stops. Clocked bare, the host's last answer
 * would stand for every one of them. */
template <typename Dut>
static void tb_frame_start(Dut *dut, const std::vector<uint8_t> &rom)
{
    /* Already on a frame's first clock, which is where a boot that settled
     * returns; going round to 524 first would waste the whole frame. */
    if (dut->wiring_scanline == 0 && dut->rootp->wiring__DOT__vid_h == 0
        && !dut->rootp->wiring__DOT__timing__DOT__tick)
        return;
    while (dut->wiring_scanline != 524)
        tb_platform_clock(dut, rom, nullptr);
    while (dut->wiring_scanline != 0)
        tb_platform_clock(dut, rom, nullptr);
}

template <typename Dut>
static void tb_capture(Dut *dut, const std::vector<uint8_t> &rom,
                       uint32_t *fb, size_t px)
{
    tb_frame_start(dut, rom);
    size_t at = 0;
    while (at < px)
    {
        tb_platform_clock(dut, rom, nullptr);
        if (dut->wiring_vid_de)
            fb[at++] = scanvideo_rgba8(dut->wiring_vid_pixel);
    }
}
#endif /* SW_BIN */

#endif /* _TESTS_BENCH_TB_MACHINE_H_ */
