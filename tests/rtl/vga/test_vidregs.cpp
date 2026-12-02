/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "Vwiring.h"
#include "Vwiring___024root.h"

#include "host/host.h"
#include "tb_machine.h"
#include "tb_rom.h"
#include "utest.h"

#include <cstring>
#include <string>
#include <vector>

static Vwiring *dut;

static uint32_t fb[640 * 480];

/* A ROM of the corpus booted, and its first frame captured. A boot
 * returns once the machine has been quiet for two frames. */
static bool boot_capture(const char *name, size_t px, std::vector<uint8_t> &rom)
{
    std::string path = std::string(ROMS_DIR "/") + name + ".rp6502";
    if (!tb_rom_read(path.c_str(), rom) || !tb_boot(dut, rom))
        return false;
    tb_capture(dut, rom, fb, px);
    return true;
}

/* As boot_capture, and the next frame the same. */
static bool boot(const char *name, size_t px)
{
    std::vector<uint8_t> rom;
    if (!boot_capture(name, px, rom))
        return false;
    static uint32_t again[640 * 480];
    tb_capture(dut, rom, again, px);
    return memcmp(again, fb, px * sizeof(uint32_t)) == 0;
}

UTEST(vidregs, console_return_restores_vsync_line)
{
    ASSERT_TRUE(boot("mode0_return", 640 * 480));
    ASSERT_EQ(dut->rootp->wiring__DOT__vga__DOT__prog__DOT__vsync_shadow, 480);
}

/* The highest scanline end in prog_bands' programs is 224 on its 320x240
 * canvas, so the vsync line is 224 rows rather than the canvas height of 240.
 * The register counts lines of timing, and a 320 wide canvas spans two of
 * them per row of graphics, so that is 448. */
UTEST(vidregs, a_short_program_moves_the_vsync_line)
{
    ASSERT_TRUE(boot("prog_bands", 320 * 240));
    ASSERT_EQ(dut->rootp->wiring__DOT__vga__DOT__prog__DOT__vsync_shadow, 448);
}

/* The whole-canvas bitmaps program every row of a 16:10 canvas, so the vsync
 * line is the canvas's height, and in lines of timing that is 400 on both:
 * 640x400 spans one line a row and 320x200 two. */
UTEST(vidregs, a_16_10_canvas_puts_the_vsync_line_at_400)
{
    ASSERT_TRUE(boot("mode3_full200", 320 * 200));
    ASSERT_EQ(dut->rootp->wiring__DOT__vga__DOT__prog__DOT__vsync_shadow, 400);
    ASSERT_TRUE(boot("mode3_full400", 640 * 400));
    ASSERT_EQ(dut->rootp->wiring__DOT__vga__DOT__prog__DOT__vsync_shadow, 400);
}

/* The sprite stage stops drawing a line whose sprites are not finished when
 * the line ends, and the emulator draws every sprite, so this CRC is of the
 * RTL's picture alone. That a row finishes inside its budget is what the
 * clock claims on sprite_pair and mode5c_pair say, in the mode suites. */
UTEST(vidregs, sprite_overrun_cuts_the_row)
{
    std::vector<uint8_t> rom;
    ASSERT_TRUE(boot_capture("sprite_overrun", 320 * 240, rom));
    /* What was painted before the row ran out: a 320 wide row has two lines
     * of timing, so the cut lands a line later than it would on one. */
    ASSERT_EQ(host_crc32(0, fb, 320 * 240 * sizeof(uint32_t)), 0xD1033AE3u);
}

/* A hundred doubled and flipped custom sprites on one row, past what its two
 * lines can draw. The emulator draws them all, so this CRC is of the RTL's
 * picture alone. */
UTEST(vidregs, custom_sprite_overrun_cuts_the_row)
{
    std::vector<uint8_t> rom;
    ASSERT_TRUE(boot_capture("mode5c_overrun", 320 * 240, rom));
    ASSERT_EQ(host_crc32(0, fb, 320 * 240 * sizeof(uint32_t)), 0xDF872245u);
}

/* mode0.sv latches its words at the start of the line it draws the
 * terminal's row 0 on. A 320 wide canvas draws row 0 on line 523, the first
 * of its pair, so a screen word written during a frame reaches every line of
 * the next one, the first included. mode0_win240's terminal begins at line 0.
 * The firmware writes the screen word as its blinks tick, so the reverse
 * screen is pinned before every clock rather than written once. */
UTEST(vidregs, a_320_wide_terminal_takes_new_words_from_its_first_line)
{
    std::vector<uint8_t> rom;
    ASSERT_TRUE(tb_rom_read(ROMS_DIR "/mode0_win240.rp6502", rom));
    ASSERT_TRUE(tb_boot(dut, rom));
    const size_t px = 320 * 240;
    static uint32_t before[320 * 240], first[320 * 240], settled[320 * 240];
    tb_capture(dut, rom, before, px);

    auto ck = [&] {
        dut->rootp->wiring__DOT__vga__DOT__mode0__DOT__screen_shadow = 4;
        tb_platform_clock(dut, rom, nullptr);
    };
    while (dut->wiring_scanline != 100)
        tb_platform_clock(dut, rom, nullptr);
    auto frame = [&](uint32_t *fb) {
        while (dut->wiring_scanline != 524)
            ck();
        while (dut->wiring_scanline != 0)
            ck();
        size_t at = 0;
        while (at < px)
        {
            ck();
            if (dut->wiring_vid_de)
                fb[at++] = scanvideo_rgba8(dut->wiring_vid_pixel);
        }
    };
    frame(first);
    frame(settled);
    ASSERT_NE(memcmp(before, settled, sizeof(settled)), 0);
    ASSERT_EQ(memcmp(first, settled, sizeof(settled)), 0);
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    Verilated::commandArgs(argc, const_cast<char **>(argv));
    dut = new Vwiring;
    int rc = utest_main(argc, argv);
    tb_free(dut);
    return rc;
}
