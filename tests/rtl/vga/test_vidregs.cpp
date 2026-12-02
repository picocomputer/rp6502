/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The VGA on the machine, firmware and fabric together: the sprite overrun
 * pins, the terminal's word latch and blink, and the font store. The
 * machine boots once and each case loads its ROM into its own fork
 * (tb_fork.h).
 */

#include "Vwiring.h"
#include "Vwiring___024root.h"

extern "C"
{
#include "core/sys/sys.h"
#include "core/term/font.h"
}
#include "host/host.h"
#include "tb_asm.h"
#include "tb_fork.h"
#include "tb_machine.h"
#include "tb_rom.h"

#include <cstring>
#include <string>
#include <vector>

static Vwiring *dut;

/* A ROM of the corpus. */
static bool corpus_load(const char *name, std::vector<uint8_t> &rom)
{
    std::string path = std::string(ROMS_DIR "/") + name + ".rp6502";
    return tb_rom_read(path.c_str(), rom) && tb_load(dut, rom);
}

/* The sprite stage stops drawing a line whose sprites are not finished when
 * the line ends, and the emulator draws every sprite, so this CRC is of the
 * RTL's picture alone. That a row finishes inside its budget is what the
 * clock claims on sprite_pair and mode5c_pair say, in the mode suites. */
UTEST(vidregs, sprite_overrun_cuts_the_row)
{
    std::vector<uint8_t> rom;
    ASSERT_TRUE(corpus_load("sprite_overrun", rom));
    static uint32_t fb[320 * 240];
    tb_capture(dut, rom, fb, 320 * 240);
    /* What was painted before the row ran out: a 320 wide row has two lines
     * of timing, so the cut lands a line later than it would on one. */
    ASSERT_EQ(host_crc32(0, fb, sizeof fb), 0xD1033AE3u);
}

/* A hundred doubled and flipped custom sprites on one row, past what its two
 * lines can draw. The emulator draws them all, so this CRC is of the RTL's
 * picture alone. */
UTEST(vidregs, custom_sprite_overrun_cuts_the_row)
{
    std::vector<uint8_t> rom;
    ASSERT_TRUE(corpus_load("mode5c_overrun", rom));
    static uint32_t fb[320 * 240];
    tb_capture(dut, rom, fb, 320 * 240);
    ASSERT_EQ(host_crc32(0, fb, sizeof fb), 0xDF872245u);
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
    ASSERT_TRUE(corpus_load("mode0_win240", rom));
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

/* A cell of mode0's cell memory, a byte lane at a time. */
static void term_cell_set(size_t i, uint32_t v)
{
    auto *r = dut->rootp;
    r->wiring__DOT__vga__DOT__mode0__DOT__cell0[i] = (uint8_t)v;
    r->wiring__DOT__vga__DOT__mode0__DOT__cell1[i] = (uint8_t)(v >> 8);
    r->wiring__DOT__vga__DOT__mode0__DOT__cell2[i] = (uint8_t)(v >> 16);
    r->wiring__DOT__vga__DOT__mode0__DOT__cell3[i] = (uint8_t)(v >> 24);
}

/* Lines 400 to 415, the terminal's row 25, in blink phase blink. The
 * phase is forced through a frame boundary first, where the row's words
 * latch. The firmware writes its own phase to screen_shadow as it ticks,
 * so the phase is written again before every clock rather than once. */
static void capture_row25(const std::vector<uint8_t> &rom, int blink,
                          uint32_t *fb)
{
    auto ck = [&] {
        dut->rootp->wiring__DOT__vga__DOT__mode0__DOT__screen_shadow = (uint8_t)blink;
        tb_platform_clock(dut, rom, nullptr);
    };
    while (dut->wiring_scanline != 524)
        ck();
    while (dut->wiring_scanline != 400)
        ck();
    size_t at = 0;
    while (at < 16 * 640)
    {
        ck();
        if (dut->wiring_vid_de)
            fb[at++] = scanvideo_rgba8(dut->wiring_vid_pixel);
    }
}

/* The terminal advances its blink phase every TERM_BLINK_TICK_FRAMES, which
 * is 10 frames, and a TERM_ATTR_BLINK cell follows bit 1 of the phase, so
 * the cell changes state every 20 frames. The case forces the blink bits of
 * mode0's screen_shadow to the phase it checks instead of simulating those
 * frames. */
UTEST(blink, off_phase_blanks_the_glyph)
{
    std::vector<uint8_t> rom;
    ASSERT_TRUE(corpus_load("mode0_session", rom));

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

/* Code page cp asked for with the code page call, whose answer is the page
 * in force; then, through the attribute, each of sets, and the page read
 * back. Every answer is printed. */
static std::vector<uint8_t> rom_code_pages(const std::vector<uint16_t> &calls,
                                           const std::vector<uint16_t> &sets)
{
    const uint8_t ATTR_CODE_PAGE = 0x02;
    tb_asm a;
    for (uint16_t cp : calls)
    {
        a.store(TB_API_A, (uint8_t)cp);
        a.store(TB_API_X, (uint8_t)(cp >> 8));
        a.call(0x03);
        a.put_ax();
    }
    for (uint16_t cp : sets)
    {
        a.pushl(cp);
        a.call_a(0x0B, ATTR_CODE_PAGE);
        a.put_ax();
    }
    a.call_a(0x0A, ATTR_CODE_PAGE);
    a.put_ax();
    a.stp();
    return tb_rom_image(TB_ORG, a.b);
}

template <typename Face>
static uint8_t face_byte(Face &face, size_t at)
{
    return (uint8_t)(face[at / 4] >> (8 * (at % 4)));
}

static uint16_t reported(const std::string &out, size_t at)
{
    return (uint16_t)((uint8_t)out[at] | ((uint8_t)out[at + 1] << 8));
}

/* The font store holds what font.c makes for code page cp. */
static void store_holds(int *utest_result, uint16_t cp)
{
    font_init();
    font_set_code_page(cp);
    auto *r = dut->rootp;
    for (size_t i = 0; i < sizeof(font16); i++)
        ASSERT_EQ(face_byte(r->wiring__DOT__vga__DOT__font__DOT__f16, i), font16[i]);
    for (size_t i = 0; i < sizeof(font8); i++)
        ASSERT_EQ(face_byte(r->wiring__DOT__vga__DOT__font__DOT__f8, i), font8[i]);
}

/* The boot image is code page 437, and the attribute reads it back. */
UTEST(fontstore, boot_image_matches_font_init)
{
    std::string out;
    ASSERT_TRUE(tb_load(dut, rom_code_pages({}, {}), &out));
    ASSERT_EQ(out.size(), (size_t)2);
    ASSERT_EQ(reported(out, 0), (uint16_t)437);
    store_holds(utest_result, 437);
}

/* Code page 866, set with the call and again through the attribute, stays
 * in force through the call for 999 and the attribute's set of 1252,
 * pages the fonts do not have. */
UTEST(fontstore, a_code_page_set_stays_through_unknown_ones)
{
    std::string out;
    ASSERT_TRUE(tb_load(dut, rom_code_pages({866, 999}, {866, 1252}), &out));
    ASSERT_EQ(out.size(), (size_t)10);
    ASSERT_EQ(reported(out, 0), (uint16_t)866);
    ASSERT_EQ(reported(out, 2), (uint16_t)866);
    ASSERT_EQ(reported(out, 4), (uint16_t)0);
    ASSERT_EQ(reported(out, 6), (uint16_t)0xFFFF);
    ASSERT_EQ(reported(out, 8), (uint16_t)866);
    store_holds(utest_result, 866);
}

static bool boot()
{
    sys_init();
    dut = new Vwiring;
    return tb_boot_idle(dut);
}

TB_FORK_MAIN(boot)
