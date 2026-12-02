/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "vga_fixture.h"

#include "mut.h"

#include "core/term/color.h"
#include "core/term/font.h"
#include "core/vga/mode/mode0.h"
#include "core/vga/prog.h"
#include "core/vga/prog_table.h"
#include "core/vga/vga.h"
#include "core/vga/vga_emu.h"

#include <string.h>

/* vga.sv's window, by the address bits it decodes, where link.ld puts the
 * firmware's memories and mmio.h its registers. */
enum
{
    WIN_CELLS = 0x000000,
    WIN_REGS = 0x010000,
    WIN_PROG = 0x020000,
    WIN_CANVAS = 0x028000,
    WIN_VSYNC_LINE = 0x028004,
    WIN_FONT16 = 0x040000,
    WIN_FONT8 = 0x042000,
    WIN_COLORS = 0x080000,
    WIN_PALETTE = 0x100000,
    WIN_PTR_SHAPE = 0x200000,
    WIN_PTR_CONFIG = 0x200008,
};

static uint32_t settled[VGA_MAX_WIDTH * VGA_MAX_HEIGHT];

void vga_fixture_init(void)
{
    static const char *const argv[] = {"test_vga"};
    mut_init(1, argv);
}

/* As test_modes settles a frame: the console goes on drawing for a few
 * frames after the program stops. */
const uint32_t *vga_fixture_boot(const char *rom, int w, int h)
{
    if (!mut_boot(rom))
        return NULL;
    const size_t bytes = (size_t)w * (size_t)h * sizeof(uint32_t);
    const uint32_t *frame = mut_frame(w, h);
    for (int i = 0; i < 8; i++)
    {
        memcpy(settled, frame, bytes);
        frame = mut_frame(w, h);
        if (!memcmp(settled, frame, bytes))
            return settled;
    }
    return NULL;
}

const uint8_t *vga_fixture_xram(void)
{
    static uint8_t copy[0x10000];
    mut_xram(0, copy, sizeof copy);
    return copy;
}

/* A memory the firmware keeps in the window, a word at a time, the first
 * byte in the low bits. */
static void put_bytes(void (*put)(uint32_t, uint32_t), uint32_t at,
                      const volatile void *src, size_t len)
{
    const volatile uint8_t *b = src;
    for (size_t i = 0; i < len; i += 4)
    {
        uint32_t word = 0;
        for (size_t k = 0; k < 4 && i + k < len; k++)
            word |= (uint32_t)b[i + k] << (8 * k);
        put(at + (uint32_t)i, word);
    }
}

void vga_fixture_window(void (*put)(uint32_t addr, uint32_t word))
{
    for (int16_t line = 0; line < VGA_PROG_MAX; line++)
    {
        const vga_prog_t *row = vga_prog_row(line);
        for (int p = 0; p < SCANVIDEO_PLANE_COUNT; p++)
        {
            const uint32_t at = WIN_PROG + (uint32_t)(line * 16 + p * 4) * 4;
            uint8_t mode = 0;
            uint16_t attr = 0;
            vga_mode_sprite_id(row->sprite_fn[p], &mode, &attr);
            put(at, row->fill_fn[p]
                        ? vga_table_word(row->fill_mode[p], row->fill_options[p])
                        : 0);
            put(at + 4, row->fill_config[p]);
            put(at + 8, row->sprite_fn[p] ? vga_table_word(mode, attr) : 0);
            put(at + 12, vga_table_sprites(row->sprite_config[p],
                                           row->sprite_length[p]));
        }
    }
    put(WIN_CANVAS, (uint32_t)vga_get_canvas());
    put(WIN_VSYNC_LINE, (uint32_t)vga_vsync_line());
    put_bytes(put, WIN_FONT16, font16, sizeof font16);
    put_bytes(put, WIN_FONT8, font8, sizeof font8);
    put_bytes(put, WIN_CELLS, mode0_cells, sizeof mode0_cells);
    put_bytes(put, WIN_COLORS, mode0_colors, sizeof mode0_colors);
    for (unsigned i = 0; i < VTERM_PALETTE / 2; i++)
        put(WIN_PALETTE + 4 * i, mode0_palette_word(vterm_palette, i));
    put_bytes(put, WIN_REGS, &mode0_regs, sizeof mode0_regs);
    /* No pointer: the system's shapes, none shown. */
    put(WIN_PTR_CONFIG, 0xFFFF);
    put(WIN_PTR_SHAPE, 0);
}
