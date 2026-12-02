/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "Vwiring.h"
#include "Vwiring___024root.h"
#include "tb_machine.h"
#include "utest.h"
#include "verilated.h"

#include <string>
#include <vector>

static const int TB_PX = 2;
static const int TB_H_TOTAL = 800;
static const int TB_V_TOTAL = 525;

/* The machine from power on, held in reset: the beam runs regardless. */
static Vwiring *dut;

static void raster_init()
{
    dut = new Vwiring;
    dut->clk_sys = 0;
    dut->clk_a2 = 0;
    dut->clk_ph = 0;
    dut->rst_n = 0;
    dut->eval();
}

static void raster_free()
{
    tb_free(dut);
    dut = nullptr;
}

static void raster_clocks(int count)
{
    for (int i = 0; i < count; i++)
        tb_clock(dut);
}

static uint16_t raster_scanline()
{
    return dut->wiring_scanline;
}

static uint16_t raster_h()
{
    return dut->rootp->wiring__DOT__vid_h;
}

static bool raster_vsync()
{
    return dut->rootp->wiring__DOT__vga_vsync_pulse;
}

static bool raster_de()
{
    return dut->rootp->wiring__DOT__vga__DOT__vid_de;
}

/* The timing module has no reset input, so the frame starts at the origin
 * only because its counters power on at zero. The screen trails the beam
 * by a line: what the beam draws on line N goes out on line N + 1, so the
 * console canvas's 480 rows go out on the beam's lines 1 to 480, a pixel
 * on each pixel's last clock. The VSYNC comes once a frame, as the beam
 * starts the last line it draws: line 479 of the console canvas, as the C
 * renderer has it. */
UTEST(rtl, the_screen_trails_the_beam_by_a_line)
{
    raster_init();
    int pulses = 0;
    for (int v = 0; v < TB_V_TOTAL; v++)
        for (int h = 0; h < TB_H_TOTAL; h++)
            for (int tick = 0; tick < TB_PX; tick++)
            {
                ASSERT_EQ(raster_h(), h);
                ASSERT_EQ(raster_scanline(), v);
                bool de = h < 640 && v >= 1 && v <= 480 && tick == TB_PX - 1;
                ASSERT_EQ(raster_de(), de);
                bool at = v == 479 && h == 0 && tick == 0;
                ASSERT_EQ(raster_vsync(), at);
                pulses += raster_vsync();
                raster_clocks(1);
            }
    ASSERT_EQ(pulses, 1);
    ASSERT_EQ(raster_scanline(), 0);
    ASSERT_EQ(raster_h(), 0);
    raster_free();
}

/* catches: a vsync line the program moves taking effect mid-frame, rather
 * than as the next frame starts. The line moves after the beam has passed
 * its new place, so this frame still pulses on the old line and the next on
 * the new, once each. */
UTEST(rtl, a_moved_vsync_line_takes_effect_at_the_next_frame)
{
    raster_init();
    auto *r = dut->rootp;
    while (raster_scanline() != 300)
        raster_clocks(1);
    r->wiring__DOT__vga__DOT__prog__DOT__vsync_shadow = 240;
    std::vector<int> lines;
    for (int frame = 0; frame < 2; frame++)
    {
        while (raster_scanline() != 0)
        {
            if (raster_vsync())
                lines.push_back(raster_scanline());
            raster_clocks(1);
        }
        while (raster_scanline() == 0)
            raster_clocks(1);
    }
    ASSERT_EQ(lines.size(), (size_t)2);
    ASSERT_EQ(lines[0], 479);
    ASSERT_EQ(lines[1], 239);
    raster_free();
}

/* $FFE3 steps once a vsync pulse, and with bit 7 of $FFF0 set the pulse
 * interrupts the 6502, which a read of $FFF0 acknowledges. No firmware:
 * the program is put in SRAM and the beam is held near the vsync line, so a
 * pulse comes every few lines rather than every frame. */
UTEST(rtl, ffe3_counts_pulses_and_fff0_acknowledges_the_interrupt)
{
    /* ldy #4; ldx $FFE3; w: cpx $FFE3; beq w; ldx $FFE3; stx $FFE1; dey;
     * bne w; lda #$80; sta $FFF0; cli; wai; lda #'Q'; sta $FFE1; stp;
     * irq: pha; lda $FFF0; sta $FFE1; pla; rti */
    static const uint8_t prog[] = {
        0xA0, 0x04,
        0xAE, 0xE3, 0xFF,
        0xEC, 0xE3, 0xFF, /* w at $0205 */
        0xF0, 0xFB,
        0xAE, 0xE3, 0xFF,
        0x8E, 0xE1, 0xFF,
        0x88,
        0xD0, 0xF2,
        0xA9, 0x80,
        0x8D, 0xF0, 0xFF,
        0x58,
        0xCB,
        0xA9, 0x51,
        0x8D, 0xE1, 0xFF,
        0xDB,
        0x48,             /* irq at $0220 */
        0xAD, 0xF0, 0xFF,
        0x8D, 0xE1, 0xFF,
        0x68,
        0x40,
    };
    raster_init();
    tb_clock(dut);
    tb_clock(dut);
    dut->rst_n = 1;
    auto *r = dut->rootp;
    for (size_t i = 0; i < 0x10000; i++)
        r->wiring__DOT__sram__DOT__mem[i] = 0;
    for (size_t i = 0; i < sizeof prog; i++)
        r->wiring__DOT__sram__DOT__mem[0x0200 + i] = prog[i];
    r->wiring__DOT__ria__DOT__regs[0x1C] = 0x00;
    r->wiring__DOT__ria__DOT__regs[0x1D] = 0x02;
    r->wiring__DOT__ria__DOT__regs[0x1E] = 0x20;
    r->wiring__DOT__ria__DOT__regs[0x1F] = 0x02;
    r->wiring__DOT__resb = 1;

    std::string out;
    std::vector<int> pulses_before;
    int pulses = 0;
    for (int i = 0; i < 2000000 && !r->wiring__DOT__cpu__DOT__stop_flag; i++)
    {
        if (raster_scanline() < 476)
        {
            r->wiring__DOT__vid_v = 476;
            r->wiring__DOT__vid_h = 0;
        }
        pulses += raster_vsync();
        tb_clock(dut);
        if (dut->wiring_tx_valid)
        {
            out.push_back((char)dut->wiring_tx_data);
            pulses_before.push_back(pulses);
        }
    }
    ASSERT_TRUE(r->wiring__DOT__cpu__DOT__stop_flag);
    ASSERT_EQ(out.size(), (size_t)6);
    for (int i = 1; i < 4; i++)
        ASSERT_EQ((uint8_t)(out[i] - out[i - 1]),
                  (uint8_t)(pulses_before[i] - pulses_before[i - 1]));
    ASSERT_EQ((uint8_t)out[4], 0x80);
    ASSERT_EQ((uint8_t)out[5], 'Q');
    raster_free();
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    Verilated::commandArgs(argc, const_cast<char **>(argv));
    return utest_main(argc, argv);
}
