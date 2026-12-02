/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * tb_vga, the machine's video as wiring.sv builds it, against the C
 * renderer. Each fixture is a corpus ROM run on the emulator in this
 * process; its XRAM goes straight into XRAM's lanes and what the firmware
 * would write for it into vga.sv's window, in the vertical blanking, and
 * each line of the next frame is diffed against the C renderer's. The
 * fixtures run one after another on one model with no reset, so a setup
 * that leaves something stale for the next one fails.
 */

#include "Vtb_vga.h"
#include "Vtb_vga___024root.h"
#include "verilated.h"

#include "utest.h"

#include "corpus.h"
#include "core/vga/pixel_format.h"
#include "vga_fixture.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

UTEST_STATE();

static Vtb_vga *dut;

/* One machine clock: XRAM's port A takes its addresses on the first of
 * clk_a2's two edges, where clk_ph is low, as wiring.sv clocks it. */
static void clock1()
{
    dut->clk = 1;
    dut->clk_a2 = 0;
    dut->eval();
    dut->clk = 0;
    dut->clk_ph = 0;
    dut->clk_a2 = 1;
    dut->eval();
    dut->clk_a2 = 0;
    dut->eval();
    dut->clk_ph = 1;
    dut->clk_a2 = 1;
    dut->eval();
}

/* The last line of the beam the screen shows is 480, a line after the
 * beam drew it (vga.sv's vid_out_v), so from 481 the blanking is free to
 * load in until the next frame starts. */
static void to_blanking()
{
    while (dut->tb_v != 481)
        clock1();
}

static void put_window(uint32_t addr, uint32_t word)
{
    dut->b_stb = 1;
    dut->b_addr = addr;
    dut->b_wdata = word;
    dut->b_wstrb = 0xF;
    clock1();
    dut->b_stb = 0;
}

static void put_xram(const uint8_t *xram)
{
    auto *r = dut->rootp;
    for (int i = 0; i < 0x4000; i++)
    {
        r->tb_vga__DOT__xram__DOT__mem0[i] = xram[4 * i];
        r->tb_vga__DOT__xram__DOT__mem1[i] = xram[4 * i + 1];
        r->tb_vga__DOT__xram__DOT__mem2[i] = xram[4 * i + 2];
        r->tb_vga__DOT__xram__DOT__mem3[i] = xram[4 * i + 3];
    }
}

struct drawn
{
    int bad_lines;  /* lines that differ from the C renderer's */
    int first_line; /* the first of them, -1 for none */
    int first_x;
    uint32_t c_px, rtl_px;
};

/* Loads the emulator's settled state for rom into the model and draws one
 * frame, each line diffed against the C renderer's frame. */
static bool draw(const char *name, drawn *d)
{
    int w, h;
    if (!corpus_size(name, &w, &h))
        return false;
    char path[256];
    snprintf(path, sizeof path, "%s/%s.rp6502", ROMS_DIR, name);
    const uint32_t *ref = vga_fixture_boot(path, w, h);
    if (!ref)
        return false;

    to_blanking();
    put_xram(vga_fixture_xram());
    vga_fixture_window(put_window);
    /* The load must end in the blanking: the canvas and mode 0's words
     * latch as a frame starts. */
    if (dut->tb_v < 481)
        return false;

    *d = drawn{0, -1, 0, 0, 0};
    std::vector<uint32_t> line((size_t)w);
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w;)
        {
            clock1();
            if (dut->tb_de)
                line[(size_t)x++] = scanvideo_rgba8(dut->tb_pix);
        }
        const uint32_t *want = ref + (size_t)y * (size_t)w;
        if (!memcmp(line.data(), want, (size_t)w * sizeof(uint32_t)))
            continue;
        if (d->first_line < 0)
        {
            int x = 0;
            while (line[(size_t)x] == want[x])
                x++;
            *d = drawn{0, y, x, want[x], line[(size_t)x]};
        }
        d->bad_lines++;
    }
    return true;
}

static void expect_c(int *utest_result, const char *name)
{
    drawn d;
    const bool drew = draw(name, &d);
    if (!drew)
        fprintf(stderr, "%s: no frame to compare\n", name);
    ASSERT_TRUE(drew);
    if (d.bad_lines)
        fprintf(stderr, "%s: %d lines differ, the first at %d,%d: C %08X, "
                        "RTL %08X\n",
                name, d.bad_lines, d.first_x, d.first_line, d.c_px, d.rtl_px);
    EXPECT_EQ(d.bad_lines, 0);
}

/* The manifest's rtl rows whose names start with one of prefixes, or with
 * none of every case's when prefixes is NULL. */
static const char *const families[][3] = {
    {"mode0_", "mode1_"}, {"mode2_"}, {"mode3_"}, {"mode4"},
    {"mode5_", "sprite_"}, {"mode5c_"},
};

static bool in(const char *name, const char *const *prefixes)
{
    for (int i = 0; i < 3 && prefixes[i]; i++)
        if (!strncmp(name, prefixes[i], strlen(prefixes[i])))
            return true;
    return false;
}

static void draw_rows(int *utest_result, const char *const *prefixes)
{
    FILE *f = corpus_open();
    ASSERT_TRUE(f != nullptr);
    corpus_row_t row;
    char v[8];
    int ran = 0;
    while (corpus_next(f, &row))
    {
        if (!corpus_how(&row, "rtl", v, sizeof v))
            continue;
        bool mine = false;
        if (prefixes)
            mine = in(row.name, prefixes);
        else
        {
            mine = true;
            for (const auto &family : families)
                mine = mine && !in(row.name, family);
        }
        if (!mine)
            continue;
        expect_c(utest_result, row.name);
        ran++;
    }
    fclose(f);
    ASSERT_GT(ran, 0);
}

UTEST(vga, text_modes_0_and_1)
{
    draw_rows(utest_result, families[0]);
}

UTEST(vga, tiles_mode_2)
{
    draw_rows(utest_result, families[1]);
}

UTEST(vga, bitmaps_mode_3)
{
    draw_rows(utest_result, families[2]);
}

UTEST(vga, affine_sprites_mode_4)
{
    draw_rows(utest_result, families[3]);
}

UTEST(vga, sprites_mode_5)
{
    draw_rows(utest_result, families[4]);
}

UTEST(vga, custom_sprites_mode_5c)
{
    draw_rows(utest_result, families[5]);
}

/* The rest: the bands of one plane, the planes that draw nothing, and fills
 * under sprites. */
UTEST(vga, bands_and_mixes)
{
    draw_rows(utest_result, nullptr);
}

int main(int argc, const char *const argv[])
{
    vga_fixture_init();
    dut = new Vtb_vga;
    dut->rst_n = 0;
    for (int i = 0; i < 4; i++)
        clock1();
    dut->rst_n = 1;
    int rc = utest_main(argc, argv);
    dut->final();
    delete dut;
    return rc;
}
