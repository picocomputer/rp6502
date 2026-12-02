/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The terminal advances its blink phase every TERM_BLINK_TICK_FRAMES, which is
 * 10 frames, and a TERM_ATTR_BLINK cell follows bit 1 of the phase, so the
 * cell changes state every 20 frames. The test forces the blink bits of
 * mode0's screen_shadow to the phase it checks instead of simulating those
 * frames.
 */

#include "Vwiring.h"
#include "Vwiring___024root.h"

#include "tb_machine.h"
#include "tb_rom.h"
#include "utest.h"

#include <cstdio>
#include <cstring>
#include <vector>

static Vwiring *dut;

/* A cell of mode0's cell memory, a byte lane at a time. */
static void term_cell_set(size_t i, uint32_t v)
{
    auto *r = dut->rootp;
    r->wiring__DOT__vga__DOT__mode0__DOT__cell0[i] = (uint8_t)v;
    r->wiring__DOT__vga__DOT__mode0__DOT__cell1[i] = (uint8_t)(v >> 8);
    r->wiring__DOT__vga__DOT__mode0__DOT__cell2[i] = (uint8_t)(v >> 16);
    r->wiring__DOT__vga__DOT__mode0__DOT__cell3[i] = (uint8_t)(v >> 24);
}

/* Lines 400 to 415, the terminal's row 25, of the frame after a whole
 * one in blink phase, which the row has then taken up. The firmware writes
 * its own phase to screen_shadow as it ticks, so the phase is written
 * again before every clock rather than once. */
static void capture_row25(const std::vector<uint8_t> &rom, int blink,
                          uint32_t *fb)
{
    auto ck = [&] {
        dut->rootp->wiring__DOT__vga__DOT__mode0__DOT__screen_shadow = (uint8_t)blink;
        tb_platform_clock(dut, rom, nullptr);
    };
    for (int frame = 0; frame < 2; frame++)
    {
        while (dut->wiring_scanline != 524)
            ck();
        while (dut->wiring_scanline != 0)
            ck();
    }
    size_t at = 0;
    while (at < 416 * 640)
    {
        ck();
        if (dut->wiring_vid_de)
        {
            if (at >= 400 * 640)
                fb[at - 400 * 640] = scanvideo_rgba8(dut->wiring_vid_pixel);
            at++;
        }
    }
}

UTEST(blink, off_phase_blanks_the_glyph)
{
    std::vector<uint8_t> rom;
    ASSERT_TRUE(tb_rom_read(ROMS_DIR "/mode0_session.rp6502", rom));
    ASSERT_TRUE(tb_boot(dut, rom));

    /* A cell is a word of the cell memory: its glyph, and above it its
     * attributes, where 0x0002 is TERM_ATTR_BLINK. Its colors are the
     * erased screen's. */
    auto *r = dut->rootp;
    /* A row's latest word is in the slot it was written to since the last
     * latch, else in the slot the render reads. Its first cell is in bits
     * 12:0. */
    auto row_word = [r](int i) {
        uint32_t slot = ((r->wiring__DOT__vga__DOT__mode0__DOT__row_front
                          ^ r->wiring__DOT__vga__DOT__mode0__DOT__row_pend) >> i) & 1;
        return (uint32_t)r->wiring__DOT__vga__DOT__mode0__DOT__row_mem[2 * i + slot]
               & 0x1FFFu;
    };
    term_cell_set(row_word(25), (0x0002u << 16) | 'B');

    static uint32_t on[16 * 640], off[16 * 640];
    capture_row25(rom, 0, on);
    capture_row25(rom, 2, off);

    bool changed = false;
    for (int y = 0; y < 16 && !changed; y++)
        for (int x = 0; x < 8; x++)
            if (on[y * 640 + x] != off[y * 640 + x])
            {
                changed = true;
                break;
            }
    ASSERT_TRUE(changed);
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
