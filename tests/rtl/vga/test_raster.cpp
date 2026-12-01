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
    dut->final();
    delete dut;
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
    return dut->rootp->wiring__DOT__prog_vsync_pulse;
}

static bool raster_de()
{
    return dut->rootp->wiring__DOT__vid_de;
}

/* The timing module has no reset input, so the frame starts at the origin
 * only because its counters power on at zero. */
UTEST(rtl, power_on_starts_at_the_origin)
{
    raster_init();
    ASSERT_EQ(raster_scanline(), 0);
    ASSERT_EQ(raster_h(), 0);
    raster_free();
}

UTEST(rtl, scanline_advances_once_per_line)
{
    raster_init();
    raster_clocks(TB_H_TOTAL * TB_PX - 1);
    ASSERT_EQ(raster_scanline(), 0);
    raster_clocks(1);
    ASSERT_EQ(raster_scanline(), 1);
    raster_clocks(TB_H_TOTAL * TB_PX);
    ASSERT_EQ(raster_scanline(), 2);
    raster_free();
}

UTEST(rtl, frame_wraps_after_525_lines)
{
    raster_init();
    raster_clocks((TB_V_TOTAL - 1) * TB_H_TOTAL * TB_PX);
    ASSERT_EQ(raster_scanline(), TB_V_TOTAL - 1);
    raster_clocks(TB_H_TOTAL * TB_PX);
    ASSERT_EQ(raster_scanline(), 0);
    raster_free();
}

/* The screen trails the beam by a line: what the beam draws on line N
 * goes out on line N + 1, so the console canvas's 480 rows go out on the
 * beam's lines 1 to 480, a pixel on each pixel's last clock. */
UTEST(rtl, the_screen_trails_the_beam_by_a_line)
{
    raster_init();
    for (int v = 0; v < TB_V_TOTAL; v++)
        for (int h = 0; h < TB_H_TOTAL; h++)
            for (int tick = 0; tick < TB_PX; tick++)
            {
                ASSERT_EQ(raster_h(), h);
                ASSERT_EQ(raster_scanline(), v);
                bool de = h < 640 && v >= 1 && v <= 480 && tick == TB_PX - 1;
                ASSERT_EQ(raster_de(), de);
                raster_clocks(1);
            }
    ASSERT_EQ(raster_scanline(), 0);
    ASSERT_EQ(raster_h(), 0);
    raster_free();
}

/* The VSYNC comes once a frame, as the beam starts the last line it draws:
 * line 479 of the console canvas, as the C renderer has it. */
UTEST(rtl, vsync_comes_as_the_last_line_drawn_starts)
{
    raster_init();
    int pulses = 0;
    for (int v = 0; v < TB_V_TOTAL; v++)
        for (int h = 0; h < TB_H_TOTAL; h++)
            for (int tick = 0; tick < TB_PX; tick++)
            {
                bool at = v == 479 && h == 0 && tick == 0;
                ASSERT_EQ(raster_vsync(), at);
                pulses += raster_vsync();
                raster_clocks(1);
            }
    ASSERT_EQ(pulses, 1);
    raster_free();
}

UTEST_STATE();

int main(int argc, const char *const argv[])
{
    Verilated::commandArgs(argc, const_cast<char **>(argv));
    return utest_main(argc, argv);
}
