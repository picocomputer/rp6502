/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The video corpus's frames, each against its CRC in the manifest, which
 * tests/cpu/vga/fixtures.txt holds and vidmodes.py copies (corpus.h). On
 * the emulator every fixture runs and its CRC pins the C renderer, which
 * tb_vga (tests/rtl/vga) holds the fabric to. On the fabric only the
 * fixtures that cross from the firmware to the fabric run, the manifest's
 * "machine" rows.
 *
 * RP6502_BLESS_CRC=<path> writes the table to path with the CRC of each
 * frame drawn, which is how fixtures.txt is made.
 */

#include "core/hid/tablet.h"
#include "corpus.h"
#include "host/host.h"
#include "mut.h"
#include "utest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t settled[640 * 480];
static uint32_t trial[640 * 480];

/* A frame is taken once two in a row agree rather than at a fixed distance
 * from the boot, because the console goes on redrawing for a few frames after
 * the last byte reaches it. A scene that is already still costs two frames. */
static bool settle(uint32_t *dst, int w, int h)
{
    const size_t bytes = (size_t)w * (size_t)h * sizeof(uint32_t);
    const uint32_t *frame = mut_frame(w, h);
    for (int i = 0; i < 8; i++)
    {
        memcpy(dst, frame, bytes);
        frame = mut_frame(w, h);
        if (memcmp(dst, frame, bytes) == 0)
            return true;
    }
    return false;
}

static bool boot(const corpus_row_t *row)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.rp6502", ROMS_DIR, row->name);
    return mut_boot(path);
}

/* The settled frame's CRC, after frames more than the boot's when the row
 * says after=frames. */
static void draw_still(int *utest_result, const corpus_row_t *row, uint32_t *dst,
                       uint32_t *crc)
{
    ASSERT_TRUE(boot(row));
    char v[32];
    if (corpus_how(row, "after", v, sizeof v))
        for (int f = atoi(v); f > 0; f--)
            mut_frame(row->width, row->height);
    ASSERT_TRUE(settle(dst, row->width, row->height));
    *crc = host_crc32(0, dst, (size_t)row->width * (size_t)row->height * sizeof(uint32_t));
}

/* The pointer at x,y of the canvas of a mode 6 ROM, which asks for its
 * shape. A CRC of 0 is the frame with no pointer at all. */
static void draw_pointer(int *utest_result, const corpus_row_t *row, const char *at,
                         uint32_t *crc)
{
    int x, y;
    ASSERT_EQ(sscanf(at, "%d,%d", &x, &y), 2);
    uint32_t plain;
    draw_still(utest_result, row, settled, &plain);
    mut_pointer(x, y, 0, row->width, row->height);
    ASSERT_TRUE(settle(settled, row->width, row->height));
    *crc = host_crc32(0, settled, (size_t)row->width * (size_t)row->height * sizeof(uint32_t));
    if (*crc == plain)
        *crc = 0;
    mut_pointer_gone();
}

/* A smooth scroll, drawn frame by frame until it has landed. Frames in a
 * row that are the same are one picture, so the boot, which takes a
 * different number of frames on each machine, falls away. The scroll's pictures, between the one it starts
 * from and the one it lands on, each last per_step frames; there are steps
 * of them, and the CRC is of their CRCs and the landed picture's. */
static void draw_smooth(int *utest_result, const corpus_row_t *row, const char *how,
                        uint32_t *crc)
{
    enum
    {
        FRAMES = 100
    };
    int steps, per_step;
    ASSERT_EQ(sscanf(how, "%d,%d", &steps, &per_step), 2);
    const size_t px = (size_t)row->width * (size_t)row->height;
    ASSERT_TRUE(boot(row));
    static uint32_t crcs[FRAMES];
    static int runs[FRAMES];
    int n = 0;
    for (int f = 0; f < FRAMES; f++)
    {
        uint32_t c = host_crc32(0, mut_frame(row->width, row->height), px * sizeof(uint32_t));
        if (n && crcs[n - 1] == c)
            runs[n - 1]++;
        else
        {
            crcs[n] = c;
            runs[n++] = 1;
        }
        /* Done once a picture after the scroll's has held longer than a
         * step. */
        if (n >= steps + 2 && runs[n - 1] > per_step)
            break;
    }
    /* The landed picture holds to the end, and before the scroll's
     * pictures is the one it started from, which held while it waited. */
    ASSERT_GT(runs[n - 1], per_step);
    int moving = 0;
    while (moving < n - 1 && runs[n - 2 - moving] == per_step)
        moving++;
    ASSERT_LT(moving, n - 1);
    ASSERT_GT(runs[n - 2 - moving], per_step);
    ASSERT_EQ(moving, steps);
    *crc = host_crc32(0, &crcs[n - 1 - moving], (size_t)(moving + 1) * sizeof(uint32_t));
}

/* A pair's frame is its reference's, pixel for pixel, which names the first
 * pixel that is off. */
static void match_ref(int *utest_result, const corpus_row_t *row, const char *ref)
{
    corpus_row_t r;
    ASSERT_TRUE(corpus_find(ref, &r));
    ASSERT_EQ(r.width, row->width);
    ASSERT_EQ(r.height, row->height);
    uint32_t crc;
    draw_still(utest_result, &r, trial, &crc);
    const size_t px = (size_t)row->width * (size_t)row->height;
    for (size_t i = 0; i < px; i++)
        if (trial[i] != settled[i])
        {
            fprintf(stderr, "%s/%s differ at %zu,%zu: %08X vs %08X\n", row->name,
                    ref, i % (size_t)row->width, i / (size_t)row->width,
                    settled[i], trial[i]);
            ASSERT_EQ(settled[i], trial[i]);
        }
}

static void run_row(int *utest_result, const corpus_row_t *row, FILE *bless)
{
    char how[64];
    uint32_t got;
    if (corpus_how(row, "smooth", how, sizeof how))
        draw_smooth(utest_result, row, how, &got);
    else if (corpus_how(row, "pointer", how, sizeof how))
        draw_pointer(utest_result, row, how, &got);
    else
        draw_still(utest_result, row, settled, &got);
    const int vsync = mut_vsync_line();
    if (getenv("RP6502_BUDGET"))
        mut_measure(row->name);
    if (bless)
    {
        /* The row as it was, its vsync line the one drawn. */
        fprintf(bless, "%s %08X", row->name, got);
        for (const char *p = row->how; *p;)
        {
            const size_t len = strcspn(p, " ");
            if (strncmp(p, "vsync=", 6))
                fprintf(bless, " %.*s", (int)len, p);
            p += len;
            while (*p == ' ')
                p++;
        }
        fprintf(bless, " vsync=%d\n", vsync);
    }
    else
    {
        ASSERT_TRUE(row->blessed);
        if (got != row->crc)
            fprintf(stderr, "%s: frame crc %08X, expected %08X\n", row->name, got,
                    row->crc);
        ASSERT_EQ(got, row->crc);
        ASSERT_TRUE(corpus_how(row, "vsync", how, sizeof how) != NULL);
        ASSERT_EQ(vsync, atoi(how));
    }
    if (corpus_how(row, "ref", how, sizeof how))
        match_ref(utest_result, row, how);
}

static void run_rows(int *utest_result, const char *only)
{
    const char *bless_path = getenv("RP6502_BLESS_CRC");
    FILE *bless = bless_path ? fopen(bless_path, "w") : NULL;
    ASSERT_TRUE(!bless_path || bless);
    FILE *f = corpus_open();
    ASSERT_TRUE(f != NULL);
    corpus_row_t row;
    char v[8];
    int ran = 0;
    while (corpus_next(f, &row))
    {
        if (only ? strcmp(row.name, only) != 0 : false)
            continue;
#ifdef MODES_ON_RTL
        if (!corpus_how(&row, "machine", v, sizeof v))
            continue;
#endif
        (void)v;
        run_row(utest_result, &row, bless);
        ran++;
    }
    fclose(f);
    if (bless)
        fclose(bless);
    ASSERT_GT(ran, 0);
}

#ifndef MODES_ON_RTL
UTEST(modes, every_fixture_draws_its_frame)
{
    run_rows(utest_result, NULL);
}
#else
/* What crosses from the firmware to the fabric, one fixture a case:
 * the firmware's writes of the scanline table, mode 0's memories and the
 * pointer's, the vsync line, the canvas, and the RW engine's XRAM port
 * under the soft CPU's. */
UTEST(machine, prog_bands)
{
    run_rows(utest_result, "prog_bands");
}

UTEST(machine, mode2_composite)
{
    run_rows(utest_result, "mode2_composite");
}

UTEST(machine, text_term640)
{
    run_rows(utest_result, "text_term640");
}

UTEST(machine, mode0_return)
{
    run_rows(utest_result, "mode0_return");
}

UTEST(machine, fill_three640_16bpp_spr)
{
    run_rows(utest_result, "fill_three640_16bpp_spr");
}

UTEST(machine, mode6_system320)
{
    run_rows(utest_result, "mode6_system320");
}

UTEST(machine, mode6_custom_flip)
{
    run_rows(utest_result, "mode6_custom_flip");
}

UTEST(machine, mode0_smooth_up640)
{
    run_rows(utest_result, "mode0_smooth_up640");
}

UTEST(machine, mode0_session)
{
    run_rows(utest_result, "mode0_session");
}
#endif

MUT_MAIN()

#ifndef MODES_ON_RTL
/* The pointer over column x of row y of the 80-column console, a frame. */
static void console_pointer(int x, int y, uint8_t buttons)
{
    mut_pointer(x * 8 + 3, y * 16 + 7, buttons, 640, 480);
    mut_frame(640, 480);
}

/* A selection made with the mouse, a drag with the left button over the
 * console's text, which mode 0 draws reversed. The pointer then leaves, so
 * none of it is drawn. */
UTEST(mode0, a_selection_dragged_over_the_console_640x480)
{
    if (!mut_has_pointer())
        UTEST_SKIP("the bench drives no pointer");
    const char *name = "mode0_return";
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.rp6502", ROMS_DIR, name);
    ASSERT_TRUE(mut_boot(path));
    ASSERT_TRUE(settle(settled, 640, 480));
    const uint32_t plain = host_crc32(0, settled, 640 * 480 * sizeof(uint32_t));
    console_pointer(2, 1, 0);
    console_pointer(2, 1, TABLET_FLAG_LEFT);
    console_pointer(20, 3, TABLET_FLAG_LEFT);
    console_pointer(20, 3, 0);
    mut_pointer_gone();
    ASSERT_TRUE(settle(settled, 640, 480));
    uint32_t got = host_crc32(0, settled, 640 * 480 * sizeof(uint32_t));
    ASSERT_NE(got, plain);
    if (getenv("RP6502_BLESS_CRC"))
        printf("    0x%08X,  /* %s selected */\n", got, name);
    else
        ASSERT_EQ(got, 0x3408D1E7u);
}
#endif
