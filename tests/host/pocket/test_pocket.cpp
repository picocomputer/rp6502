/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The Pocket's whole core with its firmware, booted once with mode3_1bpp
 * and every case forked from there (tests/bench/tb_fork.h). The canvas,
 * reload and controller cases are here, the file cases in test_pfile.cpp
 * and the sleep cases in test_psleep.cpp; tb_pocket.h is the host they
 * share.
 */

#include "corpus.h"
#include "host/host.h"
#include "pocket_version.h"

#include "tb_asm.h"
#include "tb_fork.h"
#include "tb_pocket.h"
#include "tb_rom.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static size_t capture_frame(uint32_t *fb, size_t max_px, int *slot_out)
{
    size_t at = 0;
    bool started = false;
    bool de_q = false;
    int slot = -1;
    for (;;)
    {
        long sys_before = tb.sys;
        step();
        bool vid_rise = tb.sys != sys_before && ((sys_before & 1) == 0);
        if (!vid_rise)
            continue;
        if (dut->tb_pocket_vs)
        {
            if (started && at > 0)
                break;
            at = 0;
            started = true;
            continue;
        }
        if (!started)
            continue;
        /* pocket_video puts the scaler slot in rgb[23:13] only on the
         * first clk_vid cycle with de low and drives zeros after it, so a
         * sample one cycle late decodes as slot 0. */
        if (de_q && !dut->tb_pocket_de && (dut->tb_pocket_rgb & 0x7) == 0)
            slot = (int)(dut->tb_pocket_rgb >> 13);
        de_q = dut->tb_pocket_de;
        if (dut->tb_pocket_de && !dut->tb_pocket_skip && at < max_px)
            fb[at++] = dut->tb_pocket_rgb;
    }
    if (slot_out)
        *slot_out = slot;
    return at;
}

static std::vector<uint8_t> read_rom(const char *name)
{
    return read_file((std::string(ROMS_DIR "/") + name + ".rp6502").c_str());
}

/* video.json's scaler_modes entry for a canvas of height h. No two of
 * them share a height, so the height alone names the entry. */
static int scaler_slot(int h)
{
    switch (h)
    {
    case 480: return 0;
    case 360: return 1;
    case 240: return 2;
    case 180: return 3;
    case 200: return 4;
    case 400: return 5;
    }
    return -1;
}

/* The next frame is the corpus ROM name's, by its CRC, at its scaler
 * slot. */
static void check_frame(int *utest_result, const char *name, uint32_t expect)
{
    int ow = 0, oh = 0;
    ASSERT_TRUE(corpus_size(name, &ow, &oh));

    static uint32_t fb[640 * 480];
    int slot = -1;
    const size_t got = capture_frame(fb, sizeof fb / sizeof *fb, &slot);
    ASSERT_EQ(got, (size_t)ow * (size_t)oh);

    ASSERT_EQ(slot, scaler_slot(oh));

    uint32_t crc = host_crc32(0, fb, got * sizeof(uint32_t));
    if (getenv("RP6502_BLESS_CRC"))
        fprintf(stderr, "    %-12s 0x%08X\n", name, crc);
    else if (crc != expect)
    {
        fprintf(stderr, "%s: scaler frame crc 0x%08X, expected 0x%08X\n",
                name, crc, expect);
        ASSERT_EQ(crc, expect);
    }
}

/* The ROM the machine boots with, and what it shows. */
#define BOOT_ROM "mode3_1bpp"
#define BOOT_CRC 0x41437F1Bu
#define SECOND_ROM "mode3_8bpp"
#define SECOND_CRC 0x29DB5FC9u

/* Powers on with the firmware, loads BOOT_ROM and runs until the machine
 * goes quiet: the machine every case starts from. */
static bool boot_once()
{
    std::vector<uint8_t> rom = read_rom(BOOT_ROM);
    if (rom.empty() || !boot_held(rom))
        return false;
    release_reset();
    return run_until_quiet();
}

/* A program that sets the canvas and stops. */
static std::vector<uint8_t> canvas_rom(uint16_t canvas)
{
    tb_asm p;
    p.xreg(1, 0, 0, canvas);
    p.stp();
    return tb_rom_image(TB_ORG, p.b);
}

/* The canvas a program sets reaches pocket_video, which hands the scaler
 * a frame of that canvas's size and its slot. */
static void canvas_reaches_the_scaler(int *utest_result, uint16_t canvas,
                                      int w, int h)
{
    hot_load(canvas_rom(canvas));
    ASSERT_TRUE(run_until_quiet());
    static uint32_t fb[640 * 480];
    int slot = -1;
    ASSERT_EQ(capture_frame(fb, sizeof fb / sizeof *fb, &slot),
              (size_t)w * (size_t)h);
    ASSERT_EQ(slot, scaler_slot(h));
}

/* The VGA's canvas code and timing reach pocket_video at a nonzero
 * scaler slot, the font store holds the font, and the i2s LRCK runs on
 * the whole core. Then canvases 4 and 6, codes 100 and 110, show that
 * every bit of the code crosses to pocket_video and a change is not lost
 * at the crossing. */
UTEST(pocket, canvas1_320x240)
{
    check_frame(utest_result, BOOT_ROM, BOOT_CRC);

    auto &f16 = MEM(vga__DOT__font__DOT__f16);
    static uint32_t face[1024];
    for (size_t i = 0; i < 1024; i++)
        face[i] = f16[i];
    uint32_t fcrc = host_crc32(0, face, sizeof face);
    if (getenv("RP6502_BLESS_CRC"))
        fprintf(stderr, "    %-12s 0x%08X\n", "font16 store", fcrc);
    else
        ASSERT_EQ(fcrc, 0x0A77F72Cu);

    int lrck_flips = 0;
    int lrck_q = dut->tb_pocket_lrck;
    for (int i = 0; i < 200000; i++)
    {
        step();
        if ((int)dut->tb_pocket_lrck != lrck_q)
        {
            lrck_q = dut->tb_pocket_lrck;
            lrck_flips++;
        }
    }
    ASSERT_GT(lrck_flips, 50);

    canvas_reaches_the_scaler(utest_result, 4, 640, 360);
    canvas_reaches_the_scaler(utest_result, 6, 640, 400);
}

/* A reload from the Core Settings menu with no reset: the firmware puts
 * the 6502 in reset at the host's request and then runs the new ROM. */
UTEST(pocket, hot_reload_without_a_reset)
{
    std::vector<uint8_t> second = read_rom(SECOND_ROM);
    ASSERT_TRUE(second.size() > 0);
    /* The host asks to write the ROM slot before it writes the image, and
     * the running 6502 is in reset within a few clocks of the request,
     * before any of the new image lands. */
    ASSERT_TRUE((int)MEM(resb));
    request_write();
    for (int i = 0; i < 20; i++)
        a_edge();
    ASSERT_FALSE((int)MEM(resb));
    host_load(second);

    ASSERT_TRUE(run_until_quiet());
    check_frame(utest_result, SECOND_ROM, SECOND_CRC);
}

/* Whether the SDRAM holds the firmware's first bytes as the file has
 * them. They are the ROM block, which nothing stores to. */
static bool rom_holds(const std::vector<uint8_t> &fw, size_t n)
{
    auto &chip = dut->rootp->tb_pocket__DOT__chip__DOT__mem;
    for (size_t i = 0; i + 1 < n && i + 1 < fw.size(); i += 2)
        if (chip[(TB_STAGE_MEM_BASE + i) >> 1]
            != (uint16_t)(fw[i] | (fw[i + 1] << 8)))
            return false;
    return true;
}

/* The firmware's code is longer than this. */
#define FW_CODE 0x10000u

/* A reset with the soft CPU's memory left unfit to run, both blocks,
 * then the firmware streamed over the bridge as the host sends it, a data
 * slot, and a ROM after it. The writes land because the machine is in
 * reset, and the soft CPU boots from them through an empty cache and
 * makes its RAM block again. */
UTEST(pocket, a_reset_and_a_bridge_reload_boot_clean)
{
    std::vector<uint8_t> fw = tb_stage_firmware(SW_BIN);
    ASSERT_GT(fw.size(), (size_t)FW_CODE);

    dut->reset_n = 0;
    for (int i = 0; i < 40; i++)
        a_edge();
    ASSERT_EQ((int)dut->rootp->tb_pocket__DOT__core__DOT__run, 0);
    tb_stage_poke(dut->rootp->tb_pocket__DOT__chip__DOT__mem,
                  TB_STAGE_MEM_BASE,
                  std::vector<uint8_t>(TB_STAGE_MEM_SIZE, 0xFF));
    ASSERT_FALSE(rom_holds(fw, FW_CODE));

    host_put_bytes(TB_STAGE_MEM_BASE, fw.data(), fw.size());
    std::vector<uint8_t> second = read_rom(SECOND_ROM);
    ASSERT_TRUE(second.size() > 0);
    host_load(second);
    dut->reset_n = 1;
    ASSERT_TRUE(run_until_quiet());
    check_frame(utest_result, SECOND_ROM, SECOND_CRC);
    ASSERT_TRUE(rom_holds(fw, FW_CODE));
}

/* An empty card file in the ROM slot is a ROM of 0 bytes, which the
 * loader refuses on the console as it refuses an empty .rp6502 on every
 * machine, and the 6502 never runs. The machine boots with it: a reload of
 * an empty file into a running machine posts a size of 0, which the
 * firmware does not take as a load. */
UTEST(pocket, an_empty_rom_is_refused)
{
    static const char refusal[] = "?ROM data invalid";
    ASSERT_TRUE(boot_held({}));
    release_reset();

    bool ran = false, said = false;
    for (int frame = 0; frame < 60 && !said; frame++)
    {
        for (long n = 0; n < 840000L;)
        {
            long sys_before = tb.sys;
            step();
            if (tb.sys == sys_before)
                continue;
            n++;
            ran |= (bool)MEM(resb);
        }
        said = screen().find(refusal) != std::string::npos;
    }
    ASSERT_TRUE(said);
    ASSERT_FALSE(ran);
}

/* The image's register layout version, the word after its reset jump. */
#define FW_REG_VERSION 4u

static uint32_t fw_word(const std::vector<uint8_t> &fw, size_t at)
{
    return (uint32_t)fw[at] | ((uint32_t)fw[at + 1] << 8)
           | ((uint32_t)fw[at + 2] << 16) | ((uint32_t)fw[at + 3] << 24);
}

/* A firmware built for another bitstream stops before it uses a register.
 * The 6502 stays in reset, nothing is said on either console, and the
 * screen stays black for three frames of 840,000 clk_sys cycles. A
 * firmware that runs on releases the 6502 about 1,570,000 cycles from
 * power-on and lights the screen soon after. */
UTEST(pocket, a_firmware_of_another_register_layout_stops)
{
    std::vector<uint8_t> fw = tb_stage_firmware(SW_BIN);
    ASSERT_GT(fw.size(), (size_t)FW_CODE);
    ASSERT_EQ((uint32_t)POCKET_REG_VERSION, fw_word(fw, FW_REG_VERSION));
    fw[FW_REG_VERSION] ^= 1;
    std::vector<uint8_t> rom = read_rom(BOOT_ROM);
    ASSERT_TRUE(rom.size() > 0);
    ASSERT_TRUE(power_on(tb_apfcard{}, false));
    tb_stage_poke(dut->rootp->tb_pocket__DOT__chip__DOT__mem,
                  TB_STAGE_MEM_BASE, fw);
    stage(rom);
    release_reset();

    bool said = false, ran = false, lit = false;
    for (long n = 0; n < 3 * 840000L;)
    {
        long sys_before = tb.sys;
        step();
        if (tb.sys == sys_before)
            continue;
        n++;
        said |= dut->tb_pocket_tx_valid || dut->tb_pocket_rv_tx_valid;
        ran |= (bool)MEM(resb);
        lit |= dut->tb_pocket_de && !dut->tb_pocket_skip && dut->tb_pocket_rgb;
    }
    ASSERT_FALSE(said);
    ASSERT_FALSE(ran);
    ASSERT_FALSE(lit);
}

/* A program that maps the gamepads into XRAM at at and stops. */
static std::vector<uint8_t> gamepad_mapper(uint16_t at)
{
    tb_asm p;
    /* For xreg device 0, channel 0, index 2 the word is the XRAM
     * address of the gamepad block, which holds four 10-byte records. */
    p.xreg(0, 0, 2, at);
    p.stp();
    return tb_rom_image(TB_ORG, p.b);
}

static uint8_t xram_at(uint16_t a)
{
    size_t w = a >> 2;
    switch (a & 3)
    {
    case 0: return MEM(xram__DOT__mem0)[w];
    case 1: return MEM(xram__DOT__mem1)[w];
    case 2: return MEM(xram__DOT__mem2)[w];
    default: return MEM(xram__DOT__mem3)[w];
    }
}

static void run_frames(int n)
{
    int prev = dut->tb_pocket_vs;
    long budget = (long)n * 900000L;
    while (n > 0 && budget-- > 0)
    {
        step();
        int vs = dut->tb_pocket_vs;
        if (vs && !prev)
            n--;
        prev = vs;
    }
}

UTEST(pocket, the_gamepad_the_dock_holds_reaches_xram)
{
    static const uint16_t AT = 0xFF00;
    /* Bits 31:28 of a controller's key word are its type, and apf.c
     * mounts type 2 as a gamepad. */
    static const uint32_t TYPE_PAD = 2u << 28;

    hot_load(gamepad_mapper(AT));
    ASSERT_TRUE(run_until_quiet());
    ASSERT_EQ((uint32_t)xram_at(AT), 0u);

    /* Key bit 1 is down on the d-pad and key bit 4 is A. */
    dut->cont1_key = TYPE_PAD | (1u << 1) | (1u << 4);
    run_frames(2);
    ASSERT_EQ((uint32_t)(xram_at(AT) & 0x80), 0x80u);   /* connected */
    ASSERT_EQ((uint32_t)(xram_at(AT) & 0x0F), 0x02u);   /* dpad down */
    ASSERT_EQ((uint32_t)(xram_at(AT + 2) & 0x01), 0x01u); /* button0: A */
    ASSERT_EQ((uint32_t)xram_at(AT + 10), 0u);

    dut->cont1_key = 0;
    run_frames(2);
    for (int i = 0; i < 10; i++)
        ASSERT_EQ((uint32_t)xram_at(AT + i), 0u);
}

TB_FORK_MAIN(boot_once)
