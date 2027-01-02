#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause
"""Writes the video corpus: a ROM for each line of fixtures.txt. Each one
fills XRAM, sets a canvas and its modes, and stops."""

import argparse
import sys
from pathlib import Path

import build
from rp6asm import Program

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("--out", type=Path, required=True,
                help="directory to write the corpus into")
ap.add_argument("--table", type=Path, required=True,
                help="fixtures.txt: one line per ROM, its name, the CRC of "
                     "its frame and how the tests read it")
ap.add_argument("--emit-manifest", type=Path,
                help="one line per ROM: name width height, then the table's")

TESTS = Path(__file__).resolve().parents[2]
CANVAS_SIZE = {0: (640, 480), 1: (320, 240), 2: (320, 180),
               3: (640, 480), 4: (640, 360), 5: (320, 200), 6: (640, 400)}

# Every ROM begins with this. A palette or a font of $FFFF is the built-in one.
HEAD = """
.include "test.inc"

.macro mode1_config left, top, columns, rows, cells, palette=$FFFF, font=$FFFF, x_wrap=0, y_wrap=0
        .byte   x_wrap, y_wrap
        int16([left, top, columns, rows])
        .word   cells, palette, font
.end

.macro mode2_config left, top, columns, rows, cells, tiles, palette=$FFFF, x_wrap=0, y_wrap=0
        .byte   x_wrap, y_wrap
        int16([left, top, columns, rows])
        .word   cells, palette, tiles
.end

.macro mode3_config left, top, width, height, pixels, palette=$FFFF, x_wrap=0, y_wrap=0
        .byte   x_wrap, y_wrap
        int16([left, top, width, height])
        .word   pixels, palette
.end

        .segment CODE, at=$0200
reset:
"""

# Each ROM: its Program, and the canvas that it ends on.
ROMS = {}


def rom(name, canvas, text=None, ends_on=None):
    """Begins a ROM, which prints text if given, then sets its canvas. What a
    caller adds goes after this, and main() adds the stp that ends it."""
    p = Program(TESTS / "lib")
    ROMS[name] = p, canvas if ends_on is None else ends_on
    p.asm(HEAD)
    if text:
        p.asm("        say     text")
    if canvas is not None:
        p.asm("        xreg    1, 0, 0, canvas")
    return p


def ramp(count, step=13, first=7):
    """Bytes for a picture: each is step more than the one before."""
    return bytes((first + i * step) & 0xFF for i in range(count))


def words(count, step=13, first=5):
    """Words for a picture, the same way."""
    return [(first + i * step) & 0xFFFF for i in range(count)]


# Bit 5 of a color is the alpha bit, and makes the color opaque when set.
OPAQUE = 0x0020


def palette(count, step=2657, first=0):
    """Opaque colors."""
    return [(OPAQUE | (first + i * step)) & 0xFFFF for i in range(count)]


def letters(count):
    return [ord("A") + i % 60 for i in range(count)]


def text_cells(count, k=0):
    """8 bpp cells of mode 1: a character, its foreground and background."""
    return bytes(b for i, letter in enumerate(letters(count))
                 for b in (letter, (i * 5 + 1 + k) & 0xFF, (i * 11 + 2 + k) & 0xFF))


def bitmap_size(w, h, bpp):
    return (w * bpp + 7) // 8 * h


def bitmap(p, left, top, w, h, attr=3, bpp=8):
    """A bitmap on plane 0 for sprites to be drawn over."""
    p.asm("""
        xreg    1, 0, 1, 3, attr, $01A0, 0, 0, 0
        .segment BITMAP_CONFIG, at=$01A0, in=XRAM
        mode3_config left, top, w, h, $2000
        .segment BITMAP, at=$2000, in=XRAM
        .byte   ramp(bitmap_size(w, h, bpp))
        .segment CODE
    """)


def mode3(name, canvas, attr, bpp, w, h, left, top, xram_pal,
          x_wrap=False, y_wrap=False, config_ptr=0x0100, pal_ptr=0x0200,
          data_ptr=0x0800, data=None):
    if not xram_pal:
        pal_ptr = 0xFFFF
    if data is None:
        data = ramp(bitmap_size(w, h, bpp))
    rom(name, canvas).asm("""
        xreg    1, 0, 1, 3, attr, config_ptr, 0, 0, 0
        .segment CONFIG, at=config_ptr, in=XRAM
        mode3_config left, top, w, h, data_ptr, pal_ptr, int(x_wrap), int(y_wrap)
        .segment PIXELS, at=data_ptr, in=XRAM
        .byte   data
    .if xram_pal
        .segment PALETTE, at=pal_ptr, in=XRAM
        uint16(palette(1 << bpp))
    .end
        .segment CODE
    """)


def mode1(name, canvas, attr, wchars, hchars, left, top, xram_pal, xram_font,
          x_wrap=False, y_wrap=False, pal_ptr=0x0200, config_ptr=0x0100):
    fmt = attr & 7
    font_height = 16 if attr & 8 else 8
    colors = {0: 2, 1: 16, 2: 16, 3: 256}.get(fmt)
    if not xram_pal:
        pal_ptr = 0xFFFF
    font_ptr = 0x4000 if xram_font else 0xFFFF
    rom(name, canvas).asm("""
        xreg    1, 0, 1, 1, attr, config_ptr, 0, 0, 0
        .segment CONFIG, at=config_ptr, in=XRAM
        mode1_config left, top, wchars, hchars, $0800, pal_ptr, font_ptr, int(x_wrap), int(y_wrap)
        .segment CELLS, at=$0800, in=XRAM
    .if fmt == 0                    ; 1 bpp
        .byte   letters(wchars * hchars)
    .elif fmt <= 2                  ; 4 bpp
      .for i, letter in enumerate(letters(wchars * hchars))
        .byte   letter, (i * 3 + 1) & $FF
      .end
    .elif fmt == 3                  ; 8 bpp
        .byte   text_cells(wchars * hchars)
    .else                           ; 16 bpp
      .for i, letter in enumerate(letters(wchars * hchars))
        .byte   letter, i & $FF     ; VGA ignores the attributes byte
        uint16([(OPAQUE | i * 3141) & $FFFF, (OPAQUE | i * 2718 + 9) & $FFFF])
      .end
    .end
    .if xram_pal
        .segment PALETTE, at=pal_ptr, in=XRAM
        uint16(palette(colors, first=5))
    .end
    .if xram_font
        .segment FONT, at=font_ptr, in=XRAM
        .byte   ramp(256 * font_height, 7, 3)
    .end
        .segment CODE
    """)


MODE2_TILES = 6
MODE2_CUSTOM = 0x1000
MODE2_HDBL = 0x2000
MODE2_VDBL = 0x4000


def mode2_map(columns, rows):
    return bytes((i * 5 + 2) % MODE2_TILES for i in range(columns * rows))


def mode2_size(w, h):
    return MODE2_CUSTOM | (w // 4 - 1) << 4 | (h // 4 - 1) << 8


def mode2_tiles(attr):
    bpp = 1 << (attr & 3)
    if attr & MODE2_CUSTOM:
        size = bitmap_size(((attr >> 4 & 15) + 1) * 4, ((attr >> 8 & 15) + 1) * 4, bpp)
    else:
        side = 16 if attr & 8 else 8
        size = bitmap_size(side, side, bpp)
    return b"".join(ramp(size, 7, t * 31 + 3) for t in range(MODE2_TILES))


def mode2(name, canvas, attr, wt, ht, left, top, x_wrap, y_wrap, xram_pal,
          pal_ptr=0x0200, tile_ptr=0x4000):
    bpp = 1 << (attr & 3)
    if not xram_pal:
        pal_ptr = 0xFFFF
    tiles = mode2_tiles(attr)
    # A tile set may run off the end of XRAM. The rest of it is at $0000,
    # where a renderer that wraps around would find it.
    fits = 0x10000 - tile_ptr
    rom(name, canvas).asm("""
        xreg    1, 0, 1, 2, attr, $0100, 0, 0, 0
        .segment CONFIG, at=$0100, in=XRAM
        mode2_config left, top, wt, ht, $0800, tile_ptr, pal_ptr, int(x_wrap), int(y_wrap)
        .segment MAP, at=$0800, in=XRAM
        .byte   mode2_map(wt, ht)
        .segment TILES, at=tile_ptr, in=XRAM
        .byte   tiles[:fits]
    .if tiles[fits:]
        .segment TILES_REST, at=$0000, in=XRAM
        .byte   tiles[fits:]
    .end
    .if xram_pal
        .segment PALETTE, at=pal_ptr, in=XRAM
        uint16(palette(1 << bpp))
    .end
        .segment CODE
    """)


# The images and the palettes of the mode 5 sprites. The palettes are clear of
# the descriptors at $0100: eight bytes a sprite in mode5, ten in mode5c,
# which reach $0400 after 76 sprites.
MODE5_IMAGES = 0x4000
MODE5_PALETTES = 0x0400


def mode5_image(im, w, h, bpp):
    return ramp(bitmap_size(w, h, bpp), 13, im * 47 + 5)


def mode5_palette(pn, count=256):
    """Color 0 is clear, and the others are opaque."""
    return [0] + palette(count, first=pn * 97)[1:]


def mode5_palette_ptr(ps):
    """A sprite's palette is None for the built-in one, a palette number,
    "odd" or "half" for the first one from its second byte or its second
    color, or ("at", pointer)."""
    if isinstance(ps, tuple):
        return ps[1]
    if isinstance(ps, int):
        return MODE5_PALETTES + ps * 0x400
    return {None: 0xFFFF, "odd": MODE5_PALETTES + 1, "half": MODE5_PALETTES + 2}[ps]


def mode5(name, canvas, attr, plane, sprites, n_pals=1, before=None,
          desc_ptr=0x0100):
    """before is a function that adds other modes to the ROM first."""
    bpp = 1 << (attr & 3)
    side = 8 << ((attr >> 3) & 7)
    size = bitmap_size(side, side, bpp)
    n_images = max(im for left, top, im, ps in sprites) + 1
    p = rom(name, canvas)
    if before:
        before(p)
    p.asm("""
        xreg    1, 0, 1, 5, attr, desc_ptr, len(sprites), plane, 0, 0
        .segment SPRITES, at=desc_ptr, in=XRAM
    .for left, top, im, ps in sprites
        int16([left, top])
        .word   MODE5_IMAGES + im * size, mode5_palette_ptr(ps)
    .end
        .segment IMAGES, at=MODE5_IMAGES, in=XRAM
    .for im in range(n_images)
        .byte   mode5_image(im, side, side, bpp)
    .end
    ; A palette is followed by one more transparent entry, which a sprite
    ; whose palette starts a halfword in reads as its last color. XRAM
    ; holds whatever the last ROM left there, so it is written here.
    .for pn in range(n_pals)
        .segment PALETTE{pn}, at=MODE5_PALETTES + pn * $400, in=XRAM
        uint16([mode5_palette(pn, 1 << bpp), 0])
    .end
        .segment CODE
    """)


MODE5_HFLIP = 0x10
MODE5_VFLIP = 0x20
MODE5_HDBL = 0x40
MODE5_VDBL = 0x80
MODE5_ALL4 = MODE5_HFLIP | MODE5_VFLIP | MODE5_HDBL | MODE5_VDBL


def mode5c(name, canvas, plane, images, sprites, n_pals=1, before=None,
           after=None, desc_ptr=0x0100, data=()):
    """Custom sprites. An image is (w, h, bpp) at the next free byte, or
    (w, h, bpp, addr). data has the bytes of the images in place of the
    formula. before and after are functions that add to the ROM."""
    assert desc_ptr >= 0x0800 or desc_ptr + 10 * len(sprites) <= MODE5_PALETTES
    placed = []
    at = MODE5_IMAGES
    for im, (w, h, bpp, *given) in enumerate(images):
        pixels = data[im] if data else mode5_image(im, w, h, bpp)
        assert len(pixels) == bitmap_size(w, h, bpp)
        placed.append((w, h, bpp, *(given or [at]), pixels))
        if not given:
            at += len(pixels)
    p = rom(name, canvas)
    if before:
        before(p)
    p.asm("""
        xreg    1, 0, 1, 5, $38, desc_ptr, len(sprites), plane, 0, 0
        .segment SPRITES, at=desc_ptr, in=XRAM
    .for left, top, im, ps, opt in sprites
      w, h, bpp, addr, pixels = placed[im]
        int16([left, top])
        .word   addr, mode5_palette_ptr(ps)
        .byte   (h // 4 - 1) << 4 | w // 4 - 1, opt | bpp.bit_length() - 1
    .end
    .for im, (w, h, bpp, addr, pixels) in enumerate(placed)
      .if addr + len(pixels) <= $10000
        .segment IMAGE{im}, at=addr, in=XRAM
        .byte   pixels
      .end
    .end
    .for pn in range(n_pals)
        .segment PALETTE{pn}, at=MODE5_PALETTES + pn * $400, in=XRAM
        uint16(mode5_palette(pn))
    .end
        .segment CODE
    """)
    if after:
        after(p)


def img_rows(img, w, h, bpp):
    bpr = (w * bpp + 7) // 8
    mask = (1 << bpp) - 1
    rows = []
    for r in range(h):
        bits = int.from_bytes(img[r * bpr:(r + 1) * bpr], "big")
        rows.append([(bits >> (bpr * 8 - (c + 1) * bpp)) & mask
                     for c in range(w)])
    return rows


def img_pack(rows, bpp):
    out = bytearray()
    for row in rows:
        bpr = (len(row) * bpp + 7) // 8
        bits = 0
        for v in row:
            bits = (bits << bpp) | v
        # The bits past the width in a row's last byte are set, so a
        # renderer that reads them draws opaque pixels and is caught.
        tail = bpr * 8 - len(row) * bpp
        bits = (bits << tail) | ((1 << tail) - 1)
        out += bits.to_bytes(bpr, "big")
    return bytes(out)


def img_hflip(rows):
    return [row[::-1] for row in rows]


def img_vflip(rows):
    return rows[::-1]


def img_hdbl(rows):
    return [[v for v in row for _ in (0, 1)] for row in rows]


def img_vdbl(rows):
    return [row for row in rows for _ in (0, 1)]


def mode5c_pair(name, canvas, plane, images, sprites, **kw):
    """<name> draws with the sprites' flags, and <name>_ref draws the same
    picture from images transformed here, with the flags clear."""
    mode5c(name, canvas, plane, images, sprites, **kw)
    ref_images = []
    ref_sprites = []
    data = []
    made = {}
    for x, y, im, ps, opt in sprites:
        flags = opt & 0xF0
        if (im, flags) not in made:
            w, h, bpp = images[im]
            rows = img_rows(mode5_image(im, w, h, bpp), w, h, bpp)
            if flags & MODE5_HFLIP:
                rows = img_hflip(rows)
            if flags & MODE5_VFLIP:
                rows = img_vflip(rows)
            if flags & MODE5_HDBL:
                rows = img_hdbl(rows)
            if flags & MODE5_VDBL:
                rows = img_vdbl(rows)
            made[(im, flags)] = len(ref_images)
            data.append(img_pack(rows, bpp))
            ref_images.append((len(rows[0]), len(rows), bpp))
        ref_sprites.append((x, y, made[(im, flags)], ps, opt & 0x0F))
    mode5c(name + "_ref", canvas, plane, ref_images, ref_sprites,
           data=data, **kw)


def mode4_meta(side):
    """The metadata after an image, a 32-bit word for each row, which is read
    only for a sprite whose descriptor has a nonzero metadata byte. Even rows
    hold a span from texel 2 up to but not including texel side - 2, and a
    texel in it is drawn only when its alpha bit is set. Odd rows hold a span
    of the whole row and set bit 31, so the row's texels are drawn without
    the alpha test."""
    return [1 << 31 | side if row & 1 else 2 << 16 | side - 2 for row in range(side)]


# The images of the mode 4 sprites are at $6000, past the bitmap at $2000 that
# some of these ROMs draw them over, which has up to 15,000 bytes.


def mode4(name, canvas, plane, log_size, sprites, before=None, images=0x6000):
    side = 1 << log_size
    size = side * side * 2 + side * 4
    n_images = max(im for left, top, im, meta in sprites) + 1
    p = rom(name, canvas)
    if before:
        before(p)
    p.asm("""
        xreg    1, 0, 1, 4, 0, $0100, len(sprites), plane, 0, 0
        .segment SPRITES, at=$0100, in=XRAM
    .for left, top, im, meta in sprites
        int16([left, top])
        .word   images + im * size
        uint8([log_size, int(meta)])
    .end
        .segment IMAGES, at=images, in=XRAM
    .for im in range(n_images)
        uint16(words(side * side, first=im * 47 + 5))
        uint32(mode4_meta(side))
    .end
        .segment CODE
    """)


def mode4a(name, canvas, plane, log_size, sprites, before=None, images=0x6000):
    """Affine sprites. A transform is six signed 8.8 fixed-point numbers, in
    the order a00, a01, b0, a10, a11, b1."""
    side = 1 << log_size
    size = side * side * 2
    n_images = max(im for transform, left, top, im in sprites) + 1
    p = rom(name, canvas)
    if before:
        before(p)
    p.asm("""
        xreg    1, 0, 1, 4, 1, $0100, len(sprites), plane, 0, 0
        .segment SPRITES, at=$0100, in=XRAM
    .for transform, left, top, im in sprites
        int16([transform, left, top])
        .word   images + im * size
        uint8([log_size, 0])
    .end
        .segment IMAGES, at=images, in=XRAM
    .for im in range(n_images)
        uint16(words(side * side, first=im * 47 + 5))
    .end
        .segment CODE
    """)


IDENTITY = 0x100, 0, 0, 0, 0x100, 0


# The plane 2 cells have opaque foregrounds and transparent backgrounds.
rom("mode2_composite", 1).asm("""
        xreg    1, 0, 1, 3, 3, $0100, 0, 0, 0
        xreg    1, 0, 1, 2, 0, $0110, 1, 0, 0
        xreg    1, 0, 1, 1, 12, $0120, 2, 0, 0
        .segment CONFIG0, at=$0100, in=XRAM
        mode3_config 10, 20, 200, 100, $0800
        .segment CONFIG1, at=$0110, in=XRAM
        mode2_config 60, 50, 20, 8, $6000, $6100
        .segment CONFIG2, at=$0120, in=XRAM
        mode1_config 80, 60, 10, 3, $6800
        .segment PIXELS, at=$0800, in=XRAM
        .byte   ramp(200 * 100)
        .segment MAP, at=$6000, in=XRAM
        .byte   [(i * 3 + 1) % 4 for i in range(20 * 8)]
        .segment TILES, at=$6100, in=XRAM
        .byte   ramp(4 * 8, 37, 5)
        .segment CELLS, at=$6800, in=XRAM
.for i, letter in enumerate(letters(10 * 3))
        .byte   letter, i           ; VGA ignores the attributes byte
        uint16([(OPAQUE | i * 3141) & $FFFF, (i * 2718 + 9) & $FFFF & ~OPAQUE])
.end
        .segment CODE
""")

# Four layers, each on a band of scanlines, some of which overlap.
rom("prog_bands", 1).asm("""
        xreg    1, 0, 1, 2, 8, $0100, 0, 0, 224
        xreg    1, 0, 1, 3, 3, $0110, 0, 64, 128
        xreg    1, 0, 1, 1, 3, $0120, 1, 112, 176
        xreg    1, 0, 1, 2, 10, $0130, 2, 144, 208
        .segment CONFIG0, at=$0100, in=XRAM
        mode2_config -5, 0, 20, 14, $0600, $4000
        .segment CONFIG1, at=$0110, in=XRAM
        mode3_config 60, 60, 160, 72, $8000
        .segment CONFIG2, at=$0120, in=XRAM
        mode1_config 40, 100, 24, 10, $0800
        .segment CONFIG3, at=$0130, in=XRAM
        mode2_config 170, 136, 8, 5, $0B00, $5000
        .segment MAP1, at=$0600, in=XRAM
        .byte   mode2_map(20, 14)
        .segment CELLS, at=$0800, in=XRAM
        .byte   text_cells(24 * 10)
        .segment MAP2, at=$0B00, in=XRAM
        .byte   mode2_map(8, 5)
        .segment TILES1, at=$4000, in=XRAM
        .byte   mode2_tiles(8)
        .segment TILES2, at=$5000, in=XRAM
        .byte   mode2_tiles(10)
        .segment PIXELS, at=$8000, in=XRAM
        .byte   ramp(160 * 72)
        .segment CODE
""")

mode3("mode3_8bpp", 3, 3, 8, 64, 64, 10, 20, True)
mode3("mode3_1bpp", 1, 0, 1, 64, 48, 5, 7, False)
mode3("mode3_4bppr", 2, 10, 4, 40, 30, 0, 0, False)
mode3("mode3_16bpp", 4, 4, 16, 32, 16, 100, 50, False)
mode3("mode3_2bpp", 1, 1, 2, 80, 60, 3, 5, True,
      config_ptr=0x0102, pal_ptr=0x0202)
mode3("mode3_4bpp", 3, 2, 4, 100, 80, 17, 9, False)
mode3("mode3_1bppr", 2, 8, 1, 64, 40, 7, 3, False)
# In the RTL, a halfword-aligned config takes five 32-bit fetches, so a config
# pointer of 0xFFF2 puts the fifth fetch past the top of XRAM. That fetch wraps
# to word zero, and the halfword it supplies is beyond the fields mode 3 reads.
mode3("mode3_2bppr", 4, 9, 2, 90, 50, 30, 200, False, config_ptr=0xFFF2)
mode3("mode3_wrap", 1, 3, 8, 50, 40, -37, -23, True,
      x_wrap=True, y_wrap=True, config_ptr=0xFDE2, pal_ptr=0xFE00)
# A bitmap over the whole of each 16:10 canvas, down to its last row. Both are
# 64,000 bytes, so they start at $0400, where an 8 bpp palette at $0200 ends,
# to fit below the top of XRAM.
mode3("mode3_full200", 5, 3, 8, 320, 200, 0, 0, True, data_ptr=0x0400)
mode3("mode3_full400", 6, 1, 2, 640, 400, 0, 0, True, data_ptr=0x0400)

mode1("mode1_1bpp8x8", 3, 0, 30, 12, 4, 6, False, False)
mode1("mode1_4bpp8x16", 1, 10, 20, 8, 8, 5, True, False)
mode1("mode1_4bppr8x8", 2, 1, 24, 10, 0, 0, False, False)
mode1("mode1_8bpp8x8", 1, 3, 16, 9, 3, 2, True, True, config_ptr=0x0102)
mode1("mode1_16bpp8x16", 4, 12, 12, 6, 40, 30, False, False)
mode1("mode1_wrap", 1, 0, 20, 6, -13, -9, True,
      False, x_wrap=True, y_wrap=True, pal_ptr=0x0202)

mode2("mode2_1bpp8", 3, 0x000, 60, 40, 80, 60, False, False, False)
mode2("mode2_2bpp16", 1, 0x009, 12, 8, -15, -10, False, False, True)
mode2("mode2_4bpp8trim", 1, 0x232, 20, 10, -7, -9, False, False, True)
mode2("mode2_8bpp16wrap", 2, 0x00B, 12, 8, 60, 20, True, True, True)
mode2("mode2_16trim", 1, 0x359, 10, 6, 4, 2, False, False, True,
      pal_ptr=0x0206)
mode2("mode2_trimx8", 2, 0x013, 20, 8, 100, 50, False, False, True)
# Custom sizes. Rows that fill whole bytes take the byte walk; 20 pixels at
# 1bpp and 4 at 1bpp end part way into a byte. The doubled ones start at odd
# columns, so a doubled pixel is cut in half at the left edge.
mode2("mode2_c24_1bpp", 1, mode2_size(24, 24) | 0, 16, 12, -5, -7,
      False, False, True)
mode2("mode2_c24_4bpp", 3, mode2_size(24, 24) | 2, 30, 22, 13, 9,
      False, False, True)
mode2("mode2_c20x12_1bpp", 1, mode2_size(20, 12) | 0, 18, 22, -3, 2,
      False, False, False)
mode2("mode2_c12x28_2bpp", 1, mode2_size(12, 28) | 1, 30, 10, 7, -11,
      False, False, True)
mode2("mode2_c4_8bpp", 2, mode2_size(4, 4) | 3, 7, 5, -2, 3,
      True, True, True)
mode2("mode2_c64_8bpp", 1, mode2_size(64, 64) | 3, 6, 5, -37, -21,
      False, False, True)
mode2("mode2_hdbl_4bpp8", 1, MODE2_HDBL | 0x002, 20, 12, -3, 4,
      False, False, True)
mode2("mode2_vdbl_2bpp16trim", 1, MODE2_VDBL | 0x309, 10, 8, 6, -5,
      False, False, True)
mode2("mode2_dbl_c24_1bpp", 3, MODE2_HDBL | MODE2_VDBL | mode2_size(24, 24),
      7, 5, -27, -13, True, True, True)
mode2("mode2_hdbl_trim8bpp", 1, MODE2_HDBL | 0x033, 12, 10, 11, 3,
      False, False, True)
mode2("mode2_hdbl_c4_1bpp", 2, MODE2_HDBL | mode2_size(4, 8), 30, 15, -1, 0,
      False, True, False)
# A tile pointer high enough that the last tiles are addressed past the end of
# XRAM. Those tiles are not drawn, in the renderer and in mode2.sv alike, and
# the renderer never reads past the array.
mode2("mode2_tileoob", 1, 0x002, 20, 10, 5, 5, False, False, True,
      tile_ptr=0xFF80)

mode5("mode5_8x8", 1, 3, 0, [
    (10, 20, 0, 0), (14, 24, 1, 0),
    (-3, 60, 0, 0), (314, 90, 1, 0),
    (100, -4, 0, 0), (200, 236, 1, 0),
    (400, 50, 0, None),
    (40, 100, 0, "odd"),
])
mode5("mode5_16x16", 1, 9, 0, [
    (30, 40, 0, 0), (60, 50, 1, "half"), (90, 60, 0, 0),
], before=lambda p: bitmap(p, 20, 30, 80, 60))


def text_above(p):
    """Text on plane 2, over the sprites."""
    p.asm("""
        xreg    1, 0, 1, 1, 0, $01A0, 2, 0, 0
        .segment TEXT_CONFIG, at=$01A0, in=XRAM
        mode1_config 250, 100, 12, 4, $2000
        .segment TEXT, at=$2000, in=XRAM
        .byte   letters(12 * 4)
        .segment CODE
    """)


mode5("mode5_32x32", 3, 18, 0, [
    (50, 50, 0, 0), (300, 120, 1, 1), (620, 200, 0, 0),
], n_pals=2,
    before=text_above)
mode5("mode5_64x64", 2, 27, 1, [(-20, 100, 0, 0), (280, 150, 0, 0)])
# Sprites across the bottom of a 320x200 canvas: half of one below it, a
# single row of one on row 199, one wholly below it, and one that loses only
# its last row.
mode5("mode5_clip200", 5, 10, 0, [
    (40, 192, 0, 0), (100, 199, 1, 0), (160, 200, 0, 0), (220, 185, 1, None),
])

mode4("mode4_8", 1, 0, 3, [
    (12, 22, 0, False), (16, 26, 1, False),
    (-5, 70, 0, False), (315, 100, 1, False),
    (150, -3, 0, False), (90, 234, 1, False),
    (500, 10, 0, False),
])
mode4("mode4_meta16", 1, 0, 4, [
    (30, 40, 0, True), (70, 60, 1, True), (-6, 90, 0, True),
], before=lambda p: bitmap(p, 20, 30, 80, 60))
mode4("mode4_32", 3, 1, 5, [
    (100, 80, 0, True), (620, 300, 1, False),
], before=lambda p: bitmap(p, 60, 40, 200, 150, attr=2, bpp=4))
# A pair for test_modes' affine_identity_matches_plain. The identity matrix
# maps the sprite onto the image 1:1, so the affine blit has to land every
# texel where the plain blit does. Both generators build image 0 from the
# same formula, and the plain sprite reads no metadata.
mode4a("mode4a_same", 1, 0, 4, [
    (IDENTITY, 40, 50, 0),
])
mode4("mode4_same", 1, 0, 4, [
    (40, 50, 0, False),
])
mode4a("mode4a_rot", 1, 0, 5, [
    ((0x0DD, 0x080, 0x300, -0x080, 0x0DD, 0x200), 60, 60, 0),
    ((0x080, 0, 0, 0, 0x080, 0), 150, 80, 1),
    ((0x200, 0, 0x300, 0, 0x200, 0x300), 240, 100, 0),
])
mode4a("mode4a_clip", 3, 0, 4, [
    (IDENTITY, -7, 30, 0),
    (IDENTITY, 630, 90, 1),
], before=lambda p: bitmap(p, 10, 20, 120, 100))
mode4("mode4_odd", 1, 0, 3, [
    (20, 30, 0, False), (120, 60, 1, True), (-4, 150, 0, True),
], images=0x6001)
mode4a("mode4a_odd", 1, 0, 4, [
    ((0x0DD, 0x080, 0x300, -0x080, 0x0DD, 0x200), 60, 60, 0),
    (IDENTITY, 180, 90, 1),
], images=0x6001)

rom("sprite_stress", 3).asm("""
        xreg    1, 0, 1, 3, 3, $01A0, 0, 0, 0
        xreg    1, 0, 1, 4, 0, $0100, 6, 0, 0, 0
        xreg    1, 0, 1, 5, 18, $0140, 4, 1, 0, 0
        xreg    1, 0, 1, 1, 0, $01C0, 2, 0, 0
        .segment SPRITES4, at=$0100, in=XRAM
.for i in range(6)                  ; mode 4, 64x64
        int16([i * 100, 20 + i])
        .word   $4000
        uint8([6, 0])
.end
        .segment SPRITES5, at=$0140, in=XRAM
.for i in range(4)                  ; mode 5, 32x32 at 4 bpp
        int16([50 + i * 150, 30 + i * 8])
        .word   $6000, $0200
.end
        .segment CONFIG0, at=$01A0, in=XRAM
        mode3_config 0, 0, 640, 24, $8000, y_wrap=1
        .segment CONFIG2, at=$01C0, in=XRAM
        mode1_config 250, 100, 12, 4, $0300
        .segment PALETTE, at=$0200, in=XRAM
        uint16(mode5_palette(0, 16))
        .segment TEXT, at=$0300, in=XRAM
        .byte   letters(12 * 4)
        .segment IMAGE4, at=$4000, in=XRAM
        uint16(words(64 * 64))
        .segment IMAGE5, at=$6000, in=XRAM
        .byte   ramp(512, 7, 3)
        .segment PIXELS, at=$8000, in=XRAM
        .byte   ramp(640 * 24)
        .segment CODE
""")

mode5("mode5_1bpp128", 1, 32, 0, [
    (10, 40, 0, 0), (200, -30, 0, 0), (-60, 100, 0, None),
], desc_ptr=0x0102)
mode5("mode5_4bpp256", 3, 42, 0, [(30, -60, 0, 0)])

# Mode 4 sprites of several sizes: three of one texel, a 128x128 with metadata,
# and a size too large to draw.
rom("mode4_sizes", 1).asm("""
        xreg    1, 0, 1, 4, 0, $0102, 5, 0, 0, 0
        .segment SPRITES, at=$0102, in=XRAM
.for i in range(3)
        int16([5 + i, 5 + i])
        .word   $1000
        uint8([0, 0])
.end
        int16([100, 30])
        .word   $4000
        uint8([7, 1])
        int16([0, 239])
        .word   $2000
        uint8([16, 0])
        .segment DOT, at=$1000, in=XRAM
        uint16([$1234 | OPAQUE, $0FF5])
        .segment CLIPPED, at=$2000, in=XRAM
        uint16(words(640, 11, 9))
        .segment IMAGE, at=$4000, in=XRAM
        uint16(words(128 * 128))
        uint32(mode4_meta(128))
        .segment CODE
""")
rom("mode4a_sizes", 1).asm("""
        xreg    1, 0, 1, 4, 1, $0102, 2, 0, 0, 0
        .segment SPRITES, at=$0102, in=XRAM
        int16([IDENTITY, 30, 40])
        .word   $1000
        uint8([3, 0])
        int16([$0DD, $080, 0, -$080, $0DD, $2000, 170, 100])
        .word   $8000
        uint8([7, 0])
        .segment IMAGE0, at=$1000, in=XRAM
        uint16(words(8 * 8))
        .segment IMAGE1, at=$8000, in=XRAM
        uint16(words(128 * 128, 5, 11))
        .segment CODE
""")

mode5("sprite_overrun", 1, 27, 0,
      [(i * 3, 40, 0, 0) for i in range(100)], desc_ptr=0x0800)

# One sprite alone on its row, and a long list with one sprite on the
# row. The sprite on the row is the list's last, so a walk past the others
# that costs too much leaves no time to draw it, and the picture shows it.
# Mode 4's lists are long enough that a few clocks more a sprite passed over
# would overrun the two lines a 320 wide row has.
mode5("mode5_on32", 1, 17, 0, [(30, 40, 0, 0)])
mode4a("mode4a_offrow", 1, 0, 4,
       [(IDENTITY, i * 3, -100, 0) for i in range(500)]
       + [(IDENTITY, 30, 40, 0)])
mode5("mode5_offrow", 1, 9, 0,
      [(i * 3, -100, 0, 0) for i in range(200)] + [(30, 40, 0, 0)],
      desc_ptr=0x0800)
mode4("mode4_offrow", 1, 0, 4,
      [(i * 3, -100, 0, False) for i in range(500)] + [(30, 40, 0, False)])

# The same stack cut to sixty. A 64-pixel 8bpp sprite is 37 clocks once its
# palette is cached, and these images cycle through all 128 words of it,
# 384 clocks once a row: sixty need more than one line's 1,600 clocks and
# fewer than the two a 320 wide row has, and the hundred above need more
# than two. Between them they bracket the row's budget.
mode5("sprite_pair", 1, 27, 0,
      [(i * 5, 40, 0, 0) for i in range(60)])

# Custom mode 5 sprites. The 1 bpp widths 12, 20 and 4 leave bits unread at
# the end of a row.
mode5c("mode5c_depths", 1, 0,
       [(12, 8, 1), (20, 4, 1), (4, 16, 1), (16, 24, 2), (40, 16, 4),
        (8, 48, 8), (24, 12, 8)],
       [(10, 10, 0, 0, 0), (40, 10, 1, 0, 0), (80, 10, 2, 1, 0),
        (100, 10, 3, 0, 0), (140, 10, 4, "odd", 0), (200, 10, 5, None, 0),
        (230, 10, 6, 0, 0),
        (10, 100, 0, 1, 0), (40, 100, 1, None, 0), (100, 100, 3, 1, 0),
        (140, 100, 4, 0, 0), (230, 100, 6, 1, 0)],
       n_pals=2)

# Every flag together on each depth, and each flag alone on each depth: a
# row of the four flags for each image. The renderer has a copy of the blit
# for each depth, flip and doubling, and the 8 bpp image on the builtin
# palette is opaque throughout.
mode5c_pair("mode5c_all4", 1, 0,
            [(24, 16, 4), (16, 24, 8), (12, 8, 1)],
            [(20, 20, 0, 0, MODE5_ALL4), (80, 20, 1, None, MODE5_ALL4),
             (140, 20, 2, 0, MODE5_ALL4)]
            + [(20 + 60 * f, y, im, ps, flag)
               for im, y, ps in ((0, 80, 0), (1, 120, None), (2, 180, 0))
               for f, flag in enumerate((MODE5_HFLIP, MODE5_VFLIP,
                                         MODE5_HDBL, MODE5_VDBL))])

mode5c_pair("mode5c_clip", 1, 0, [(8, 8, 4), (12, 8, 1)], [
    (-5, 20, 0, 0, 0), (316, 20, 0, 0, 0),
    (30, -3, 0, 0, 0), (30, 236, 0, 0, 0),
    (-7, 60, 0, 0, MODE5_HFLIP), (316, 60, 0, 0, MODE5_HFLIP),
    (60, -6, 0, 0, MODE5_VFLIP), (60, 236, 0, 0, MODE5_VFLIP),
    (-1, 100, 0, 0, MODE5_HDBL), (305, 100, 0, 0, MODE5_HDBL),
    (-3, 120, 0, 0, MODE5_HDBL),
    (140, -1, 0, 0, MODE5_VDBL), (140, 225, 0, 0, MODE5_VDBL),
    (-1, 150, 0, 0, MODE5_ALL4), (305, 225, 0, 0, MODE5_ALL4),
    (-9, 180, 1, 0, MODE5_HDBL | MODE5_HFLIP),
])
mode5c_pair("mode5c_clip640", 3, 0, [(8, 8, 4)], [
    (636, 24, 0, 0, MODE5_HDBL), (633, 40, 0, 0, MODE5_HDBL),
    (625, 56, 0, 0, MODE5_HDBL),
    (636, 72, 0, 0, MODE5_HDBL | MODE5_HFLIP),
    (633, 88, 0, 0, MODE5_HDBL | MODE5_HFLIP),
    (625, 104, 0, 0, MODE5_HDBL | MODE5_HFLIP),
], before=lambda p: bitmap(p, 560, 20, 80, 100))

MODE5C_HALF = [
    (10, 10, 0, 0, MODE5_HFLIP), (40, 10, 1, 0, MODE5_VFLIP),
    (80, 10, 2, None, MODE5_HDBL), (140, 10, 3, 0, MODE5_VDBL),
    (180, 10, 2, "odd", MODE5_HFLIP | MODE5_VFLIP),
    (220, 10, 0, 0, MODE5_HDBL | MODE5_VDBL),
]
mode5c("mode5c_half", 1, 0, [(12, 8, 1), (16, 24, 2), (24, 16, 4),
                             (16, 16, 8)], MODE5C_HALF, desc_ptr=0x0102)
mode5c("mode5c_half_even", 1, 0, [(12, 8, 1), (16, 24, 2), (24, 16, 4),
                                  (16, 16, 8)], MODE5C_HALF)

# Palette pointers at the limit for each depth: $FE00 is the last in range
# for 8 bpp, $FFE0 for 4 bpp and $FFFC for 1 bpp. The 8 bpp palette at $FE00
# runs to $FFFF, so the 4 bpp palette at $FFC0 and the image at $FFF0 sit
# inside it and are what its words there read as. The image at $FFF2 ends
# two bytes past the end of XRAM and draws nothing.
def end_palettes(p):
    pal8 = mode5_palette(3)
    p.asm("""
        .segment PALETTE8, at=$FE00, in=XRAM
        uint16(pal8[:224])
        .segment PALETTE4, at=$FFC0, in=XRAM
        uint16(mode5_palette(4, 16))
        .segment PALETTE8_END, at=$FFE0, in=XRAM
        uint16(pal8[240:248])
        .segment CODE
    """)


mode5c("mode5c_pal", 1, 0,
       [(8, 8, 8), (8, 8, 4), (4, 4, 1), (4, 4, 8, 0xFFF0), (4, 4, 8, 0xFFF2)],
       [(10, 10, 0, ("at", 0xFE00), 0), (30, 10, 0, ("at", 0xFE02), 0),
        (50, 10, 0, ("at", 0xFFE0), 0),
        (70, 10, 1, ("at", 0xFFC0), 0), (90, 10, 1, ("at", 0xFFE2), 0),
        (110, 10, 2, None, 0), (120, 10, 2, ("at", 0xFFFC), 0),
        (130, 10, 2, ("at", 0xFFFE), 0),
        (150, 10, 3, 0, 0), (160, 10, 4, 0, 0)],
       after=end_palettes)

mode5c("mode5c_size", 1, 0,
       [(4, 4, 1), (4, 4, 8), (8, 8, 4), (64, 64, 1), (64, 64, 8),
        (32, 32, 4), (16, 64, 2)],
       [(10, 10, 0, 0, 0), (20, 10, 1, 0, 0), (30, 10, 2, 0, 0),
        (10, 30, 3, 0, 0), (90, 30, 4, 0, 0),
        (170, 30, 5, 0, MODE5_HDBL | MODE5_VDBL), (250, 30, 6, 0, MODE5_VDBL)])

# The fixed and custom forms of one scene: the images are the same bytes at
# the same addresses, and the custom sprites carry no flags.
mode5("mode5_same", 1, 10, 0, [(40, 50, 0, 0), (-6, 90, 1, 0),
                               (310, 120, 0, None)])
mode5c("mode5c_same", 1, 0, [(16, 16, 4), (16, 16, 4)],
       [(40, 50, 0, 0, 0), (-6, 90, 1, 0, 0), (310, 120, 0, None, 0)])

# A fixed list on plane 0 and a custom list on plane 1 over the same rows.
def fixed_below(p):
    p.asm("""
        xreg    1, 0, 1, 5, 27, $0200, 2, 0, 0, 0
        .segment FIXED, at=$0200, in=XRAM
        int16([10, 40])
        .word   $8000, MODE5_PALETTES
        int16([220, 40])
        .word   $8000, MODE5_PALETTES
        .segment FIXED_IMAGE, at=$8000, in=XRAM
        .byte   mode5_image(2, 64, 64, 8)
        .segment CODE
    """)


mode5c("mode5c_planes", 1, 1, [(32, 32, 4), (16, 16, 8)],
       [(100, 50, 0, 0, MODE5_HFLIP),
        (150, 60, 1, 0, MODE5_HDBL | MODE5_VDBL)],
       before=fixed_below)


def mode5c_full(name, desc_ptr):
    sprites = []
    for row, y in enumerate((40, 60, 80)):
        sprites.append((10, y, 0, None if row == 1 else 0, 0))
        sprites += [(x, y, 1, 0, 0) for x in range(40, 140, 10)]
    mode5c(name, 1, 0, [(24, 8, 2), (8, 8, 1)], sprites, desc_ptr=desc_ptr)


mode5c_full("mode5c_full", 0x0100)

mode5c("mode5c_offrow", 1, 0, [(16, 16, 4)],
       [(i * 3, -100, 0, 0, 0) for i in range(200)] + [(30, 40, 0, 0, 0)],
       desc_ptr=0x0800)
mode5c("mode5c_stack", 1, 0, [(32, 16, 8)],
       [(i * 12, 40, 0, 0, MODE5_HDBL if i & 1 else MODE5_HFLIP)
        for i in range(24)])
# The 32x8 8 bpp image holds every palette index once, so each sprite walks
# the whole palette.
mode5c("mode5c_pair", 1, 0, [(32, 8, 8)],
       [(i * 7, 40, 0, 0, MODE5_HDBL) for i in range(40)], desc_ptr=0x0800)
mode5c("mode5c_overrun", 1, 0, [(32, 8, 8)],
       [(i * 3, 40, 0, 0, MODE5_HDBL | MODE5_HFLIP) for i in range(100)],
       desc_ptr=0x0800)

# The text hides the cursor because a blinking cursor would make the frame
# a suite compares depend on when it is captured.
MODE0_SAY = ("\33[0m\33[2J\33[H\33[?25l"
             "term over bitmap\r\n"
             "\33(0lqqqqk\33(B\r\n"
             "\33[43;34m opaque \33[0m done")


def mode0_over_bitmap(name, canvas, begin=0, end=0, ends_on=None):
    p = rom(name, canvas, MODE0_SAY, ends_on)
    p.asm("""
        xreg    1, 0, 1, 3, 3, $0100, 0, 0, 0
        .segment CONFIG, at=$0100, in=XRAM
        mode3_config 20, 10, 200, 150, $0800
        .segment PIXELS, at=$0800, in=XRAM
        .byte   ramp(200 * 150)
        .segment CODE
    """)
    if ends_on is None:
        p.asm("        xreg    1, 0, 1, 0, 1, begin, end")
    else:
        p.asm("        xreg    1, 0, 0, ends_on")


mode0_over_bitmap("mode0_overlay", 3, 32, 464)
mode0_over_bitmap("mode0_win360", 4)
mode0_over_bitmap("mode0_win240", 1)
mode0_over_bitmap("mode0_win200", 5)
# A program that goes back to the console, canvas 0, without its bitmap.
mode0_over_bitmap("mode0_return", 4, ends_on=0)

# A session on the console: lines that scroll the screen, a region scroll
# inside DECSTBM margins, which permutes the rows, colors and attributes,
# the line drawing set, a line erased part way, the alternate screen and
# back, and a steady cursor shown.
SESSION = ("\33[0m\33[2J\33[H\33[?25l"
           + "".join(f"scroll line {i:02d}\r\n" for i in range(40))
           + "\33[5;10r\33[10;1H\nregion a\nregion b\nregion c\n\33[r"
           "\33[15;1H\33[1;33;44mbold yellow on blue\33[0m "
           "\33[7mreverse\33[0m \33[4;58;5;196mulcolor\33[0m "
           "\33[3mitalic\33[0m \33(0lqqk\33(B"
           "\33[16;1Hpartial line\33[8G\33[K"
           "\33[17;1H\33[31mred\33[32m green \33[1;34mbold blue\33[0m"
           "\33[18;1H\33[7mreverse\33[0m \33[4munderline\33[0m plain"
           "\33[?1049h\33[2J\33[HALT SCREEN\33[?1049l"
           "\33[20;5H\33[2 q\33[?25h")
rom("mode0_session", None, SESSION, ends_on=0)

# Double-size lines and the reverse screen, with a steady cursor on them,
# since a blinking one would make the frame depend on when it is captured.
# Every attribute line is drawn on each size, so each follows the glyph row.
MODE0_SIZES = ("\33[0m\33[2J\33[H"
               "\33#6Wide \33[4mul\33[24m \33[9mst\33[29m "
               "\33[53mov\33[55m \33[21mdu\33[24m\r\n"
               "\33#3\33[1;31mTall\33[0m \33[7mrv\33[27m \33(0lqk\33(B\r\n"
               "\33#4\33[1;31mTall\33[0m \33[7mrv\33[27m \33(0lqk\33(B\r\n"
               "plain \33[3mitalic\33[23m \33[44;33mcolor\33[0m")


def mode0text(name, canvas, text):
    rom(name, canvas, text).asm("        xreg    1, 0, 1, 0, 0, 0, 0")


mode0text("mode0_dbl640", 3, MODE0_SIZES + "\33[1;3H\33[2 q")


# Smooth scrolls (DECSCLM), drawn frame by frame. Every row has its own text,
# the region holds a double-height pair, and the cursor is hidden, so every
# step of a scroll is a picture of its own. The program waits after the text
# for the boot to be over on any machine, then scrolls the region twice and
# stops.
def mode0smooth_text(width):
    s = "\33[0m\33[2J\33[H\33[?25l"
    for r in range(30):
        s += f"\33[{r + 1};1H\33[{31 + r % 7}m{r:02} " + "abcdefghij"[r % 10] * (width // 2 - 4)
    s += "\33[0m\33[9;1H\33#3\33[1;33mTall row\33[10;1H\33#4\33[1;33mTall row\33[0m"
    return s + "\33[5;20r\33[?4h"


def mode0smooth(name, canvas, width, scroll):
    rom(name, canvas).asm("""
        xreg    1, 0, 1, 0, 0, 0, 0
        say     mode0smooth_text(width)
        ldx     #24
    frame:                          ; waits 24 frames
        lda     RIA_VSYNC
    :   cmp     RIA_VSYNC
        beq     :-
        dex
        bne     frame
        say     scroll
    """)


mode0smooth("mode0_smooth_up640", 3, 80, "\33[20;1H\n\n")
mode0smooth("mode0_smooth_down320", 1, 40, "\33[5;1H\33M\33M")


# Thirty-three colored lines said as fast as the UART takes them, with smooth
# scroll on, so the last four each wait for the one before to finish moving.
# The picture they land on has every byte.
def mode0flood_text():
    s = "\33[0m\33[2J\33[H\33[?25l\33[?4h"
    for r in range(33):
        s += f"\33[{31 + r % 7}m{r:02} " + "abcdefghij"[r % 10] * 36 + "\r\n"
    return s


mode0text("mode0_smooth_flood640", 3, mode0flood_text())

mode0text("mode0_rev320", 1, "\33[?5h" + MODE0_SIZES + "\33[1;3H\33[2 q")
# A double-width row filled to its last column leaves a wrap pending, and
# the cursor stays on that column in its own style, as on a VT100.
mode0text("mode0_wrap640", 3,
          "\33[0m\33[2J\33[H\33#6" + "0123456789" * 4 + "\33[6 q")
# Every underline style in the foreground's color and in one of its own,
# from the palette and as RGB, with a strike and an overline through one;
# RGB and faint colors; a palette entry changed after cells were drawn in
# it; and a cursor on an underlined cell.
MODE0_LINES = ("\33[0m\33[2J\33[H"
               "\33[31mentry\33[0m "
               "\33[4:1mone\33[4:2mtwo\33[4:3mcurl\33[4:4mdots\33[4:5mdash"
               "\33[0m\r\n"
               "\33[58;5;9m\33[4:1mone\33[4:2mtwo\33[4:3mcurl\33[4:4mdots"
               "\33[4:5mdash\33[0m\r\n"
               "\33[58;2;0;255;128m\33[4:3;9;53mall\33[0m "
               "\33[38;2;255;128;0;48;2;0;64;128mrgb\33[0m "
               "\33[2;32mfaint\33[0m\r\n"
               "\33#6\33[58;5;12;4:3mwide\33[4:5mjg\33[0m"
               "\33]4;1;rgb:ff/80/00\33\\")
mode0text("mode0_lines640", 3, MODE0_LINES + "\33[2;2H\33[2 q")
mode0text("mode0_lines320", 1, MODE0_LINES + "\33[1;8H\33[4 q")

# Three full-width 8bpp fills with XRAM palettes, the heaviest serial fill a
# 640-wide line can ask for: 128 palette words and 640 pixels apiece. The
# colors of the upper two planes are part opaque and part clear.
EVERY_OTHER = [(i & 1) << 5 | (i * 1031 + 5) & 0xFFFF for i in range(256)]
EVERY_PAIR = [(i >> 1 & 1) << 5 | (i * 733 + 9) & 0xFFFF for i in range(256)]
rom("fill_three640", 3).asm("""
.for plane in range(3)
        xreg    1, 0, 1, 3, 3, $0100 + plane * $40, plane, 0, 0
.end
        .segment CONFIG0, at=$0100, in=XRAM
        mode3_config 0, 0, 640, 16, $1000, $0200
        .segment CONFIG1, at=$0140, in=XRAM
        mode3_config 0, 0, 640, 16, $3800, $0400
        .segment CONFIG2, at=$0180, in=XRAM
        mode3_config 0, 0, 640, 16, $6000, $0600
        .segment PALETTE0, at=$0200, in=XRAM
        uint16(palette(256))
        .segment PALETTE1, at=$0400, in=XRAM
        uint16(EVERY_OTHER)
        .segment PALETTE2, at=$0600, in=XRAM
        uint16(EVERY_PAIR)
        .segment PIXELS0, at=$1000, in=XRAM
        .byte   ramp(640 * 16, 13, 7)
        .segment PIXELS1, at=$3800, in=XRAM
        .byte   ramp(640 * 16, 11, 3)
        .segment PIXELS2, at=$6000, in=XRAM
        .byte   ramp(640 * 16, 7, 1)
        .segment CODE
""")

# Three 80-column 8bpp text planes with XRAM palettes, every cell of every
# plane on the line: the fill the pico's three-plane test runs.
rom("text_three640", 3).asm("""
.for plane in range(3)
        xreg    1, 0, 1, 1, 3, $0100 + plane * $40, plane, 0, 0
.end
        .segment CONFIG0, at=$0100, in=XRAM
        mode1_config 0, 0, 80, 4, $1000, $0200
        .segment CONFIG1, at=$0140, in=XRAM
        mode1_config 0, 0, 80, 4, $1400, $0400
        .segment CONFIG2, at=$0180, in=XRAM
        mode1_config 0, 0, 80, 4, $1800, $0600
        .segment PALETTE0, at=$0200, in=XRAM
        uint16(palette(256, first=5))
        .segment PALETTE1, at=$0400, in=XRAM
        uint16(EVERY_OTHER)
        .segment PALETTE2, at=$0600, in=XRAM
        uint16(EVERY_PAIR)
        .segment CELLS0, at=$1000, in=XRAM
        .byte   text_cells(80 * 4)
        .segment CELLS1, at=$1400, in=XRAM
        .byte   text_cells(80 * 4, 7)
        .segment CELLS2, at=$1800, in=XRAM
        .byte   text_cells(80 * 4, 13)
        .segment CODE
""")

# The console over two of those text planes, which wrap so they are on
# every line: all three take glyphs from the one font store.
rom("text_term640", 3,
    MODE0_LINES + "\33[?25l\33[5;1H\33[4:3;58;5;10m" + "0123456789" * 8).asm("""
        xreg    1, 0, 1, 1, 3, $0100, 0, 0, 0
        xreg    1, 0, 1, 1, 3, $0140, 1, 0, 0
        xreg    1, 0, 1, 0, 2, 0, 0
        .segment CONFIG0, at=$0100, in=XRAM
        mode1_config 0, 0, 80, 4, $1000, $0200, y_wrap=1
        .segment CONFIG1, at=$0140, in=XRAM
        mode1_config 0, 0, 80, 4, $1400, $0400, y_wrap=1
        .segment PALETTE0, at=$0200, in=XRAM
        uint16(palette(256, first=5))
        .segment PALETTE1, at=$0400, in=XRAM
        uint16(EVERY_OTHER)
        .segment CELLS0, at=$1000, in=XRAM
        .byte   text_cells(80 * 4)
        .segment CELLS1, at=$1400, in=XRAM
        .byte   text_cells(80 * 4, 7)
        .segment CODE
""")

# Sixteen-bit pixels at an odd byte, so every other pixel straddles a word,
# and a wrap every 32 pixels, so each segment ends on a straddle and the
# next segment starts right behind it.
mode3("mode3_16odd_wrap", 4, 4, 16, 32, 16, -10, 50, False, x_wrap=True,
      data_ptr=0x0801)

MODE3_REVERSE = 0x08
MODE3_HDBL = 0x10
MODE3_VDBL = 0x20


def bits_reversed(data, bpp):
    # Each byte's pixels in the other order: mode 3's reversed bitmaps keep
    # their first pixel in the low bits.
    if bpp >= 8:
        return bytes(data)
    mask = (1 << bpp) - 1
    out = bytearray()
    for b in data:
        r = 0
        for k in range(8 // bpp):
            r = (r << bpp) | ((b >> (k * bpp)) & mask)
        out.append(r)
    return bytes(out)


def mode3_pair(name, canvas, attr, bpp, w, h, x, y, xram_pal, **kw):
    # <name> draws a bitmap doubled by its attributes, and <name>_ref draws
    # the same picture from a bitmap doubled here, with the bits clear.
    bm = ramp(bitmap_size(w, h, bpp))
    mode3(name, canvas, attr, bpp, w, h, x, y, xram_pal, data=bm, **kw)
    rev = bool(attr & MODE3_REVERSE) and bpp < 8
    rows = img_rows(bits_reversed(bm, bpp) if rev else bm, w, h, bpp)
    if attr & MODE3_HDBL:
        rows = img_hdbl(rows)
    if attr & MODE3_VDBL:
        rows = img_vdbl(rows)
    ref = img_pack(rows, bpp)
    mode3(name + "_ref", canvas, attr & ~(MODE3_HDBL | MODE3_VDBL), bpp,
          len(rows[0]), len(rows), x, y, xram_pal,
          data=bits_reversed(ref, bpp) if rev else ref, **kw)


# Doubled bitmaps against the same pictures doubled before they are drawn.
# Odd positions start a line on the right half of a doubled pixel, odd widths
# end a row part way into a byte, and the wraps fold at twice the width and
# height.
mode3_pair("mode3_dbl_1bpp", 1, MODE3_HDBL | MODE3_VDBL | 0, 1, 37, 20,
           -3, 5, False)
mode3_pair("mode3_hdbl_2bppr", 1, MODE3_HDBL | 9, 2, 50, 30, 7, -4, True,
           x_wrap=True)
mode3_pair("mode3_vdbl_4bpp", 1, MODE3_VDBL | 2, 4, 41, 25, 3, 11, True,
           y_wrap=True)
mode3_pair("mode3_hdbl_4bppr", 1, MODE3_HDBL | 10, 4, 33, 21, 9, 100, True)
mode3_pair("mode3_dbl_8bpp_wrap", 3, MODE3_HDBL | MODE3_VDBL | 3, 8, 50, 40,
           -37, -23, True, x_wrap=True, y_wrap=True)
mode3_pair("mode3_dbl_16bpp", 2, MODE3_HDBL | MODE3_VDBL | 4, 16, 31, 16,
           -5, 50, False, x_wrap=True)


# Layers that draw nothing, each in a band of 12 scanlines of one plane, and
# one band between them that draws, so the picture is not blank.
#
# Layers that do not wrap, placed wholly off the canvas: off the left means
# a column past the right of the layer, which once left a negative run:
# mode 2 at 4 or 8 bpp looped forever, mode 3 at 16 bpp copied 128 KB, and
# the others cleared as many pixels as the layer was off the left, so
# -30000 ran far past the line. Off the right at an odd column once wrote
# two pixels past the line at 4 bpp. The trimmed map is 28 wide, so -29 is
# off the left only when the trim is counted. A layer whose window ends
# above its band leaves the band's lines below its bottom.
#
# Sizes that do not fit: a height of 0 or a width that overflows to 0 once
# divided in the wrap, which faulted on x86 and hung the Pico. A width over
# 32767 pixels went negative and ran off the line, even for a mode 2 tile
# set past the end of XRAM. A negative count of rows once wrapped the fit
# check of mode 1 to 64 bytes and read megabytes past XRAM. A width that
# fits an int16_t only undoubled draws nothing doubled.
rom("modes_nothing_draws", 1).asm("""
.macro layer band, mode, attr, x_wrap, y_wrap, left, top, width, height, *pointers
        xreg    1, 0, 1, mode, attr, $0100 + band * $20, 0, band * 12, (band + 1) * 12
        .segment CONFIG{band}, at=$0100 + band * $20, in=XRAM
        mode{mode}_config left, top, width, height, *pointers, x_wrap=x_wrap, y_wrap=y_wrap
        .segment CODE
.end

PIXELS = $0800                      ; the cells, maps and bitmaps too
TILES  = $4000

        layer   0, 3, 0, 0, 0, -30000, 0 * 12, 32, 16, PIXELS
        layer   1, 3, 4, 0, 0, -33, 1 * 12, 32, 16, PIXELS
        layer   2, 3, 2, 0, 0, 321, 2 * 12, 32, 16, PIXELS
        layer   3, 1, 0, 0, 0, -30000, 3 * 12, 4, 2, PIXELS
        layer   4, 2, $002, 0, 0, -40, 4 * 12, 4, 2, PIXELS, TILES
        layer   5, 2, $003, 0, 0, -40, 5 * 12, 4, 2, PIXELS, TILES
        layer   6, 2, $012, 0, 0, -29, 6 * 12, 4, 2, PIXELS, TILES
        layer   7, 3, 0, 0, 0, 10, 7 * 12 - 40, 32, 16, PIXELS
        layer   8, 3, 3, 0, 0, 10, 8 * 12, 64, 12, PIXELS     ; draws
        layer   9, 1, 0, 0, 1, 0, 0, 4, 0, PIXELS
        layer   10, 1, 0, 1, 0, 0, 0, 8192, 1, PIXELS
        layer   11, 1, 0, 0, 0, 0, 0, 4096, 2, PIXELS
        layer   12, 1, 4, 0, 0, 0, 0, 21848, -32764, PIXELS
        layer   13, 2, $000, 0, 1, 0, 0, 4, 0, PIXELS, TILES
        layer   14, 2, $000, 1, 0, 0, 0, 8192, 1, PIXELS, TILES
        layer   15, 2, $000, 0, 0, 0, 0, 5000, 1, PIXELS, $FFF0
        layer   16, 3, 3, 0, 1, 0, 0, 32, 0, PIXELS
        layer   17, 3, MODE3_HDBL, 1, 0, 0, 0, 20000, 1, PIXELS

        .segment ARTWORK, at=PIXELS, in=XRAM
        .byte   ramp($3800)
        .segment TILE_SET, at=TILES, in=XRAM
        .byte   ramp($1000, 7, 3)
        .segment TILES_END, at=$FFF0, in=XRAM
        .byte   ramp($10, 5, 1)
        .segment CODE
""")

# Two 16bpp bitmaps on one line whose data pointers differ in byte parity. A
# 16bpp bitmap at an odd byte is the only fill whose words start part way into
# a pixel, so this is the only way one plane can leave a bit phase behind for
# the next plane to inherit.
rom("mode3_16parity", 3).asm("""
        xreg    1, 0, 1, 3, 4, $0100, 0, 0, 0
        xreg    1, 0, 1, 3, 4, $0180, 1, 0, 0
        .segment CONFIG0, at=$0100, in=XRAM
        mode3_config 0, 0, 640, 16, $0801, y_wrap=1
        .segment CONFIG1, at=$0180, in=XRAM
        mode3_config 0, 0, 640, 16, $8000, y_wrap=1
        .segment PIXELS0, at=$0801, in=XRAM
        .byte   ramp(640 * 16 * 2, 13, 7)
        .segment PIXELS1, at=$8000, in=XRAM
        .byte   ramp(640 * 16 * 2, 11, 3)
        .segment CODE
""")

# Three full-width 16bpp bitmaps on one line, the most expensive fill a 640
# wide canvas can be asked for: every pixel is its own halfword, so a pair of
# them is a whole word and the line leans on XRAM as hard as it can.
FILL_16BPP = """
.for plane in range(3)
        xreg    1, 0, 1, 3, 4, $0100 + plane * $40, plane, 0, 0
.end
.for plane in range(3)
        .segment CONFIG{plane}, at=$0100 + plane * $40, in=XRAM
        mode3_config 0, 0, 640, 8, $1000 + plane * $3000, y_wrap=1
.end
        .segment PIXELS0, at=$1000, in=XRAM
        .byte   ramp(640 * 8 * 2, 13, 7)
        .segment PIXELS1, at=$4000, in=XRAM
        .byte   ramp(640 * 8 * 2, 11, 3)
        .segment PIXELS2, at=$7000, in=XRAM
        .byte   ramp(640 * 8 * 2, 7, 1)
        .segment CODE
"""
rom("fill_three640_16bpp", 3).asm(FILL_16BPP)

# The same three 16bpp planes with a stack of sprites over them. Fill and
# sprites are separate engines, but they read through the same XRAM port, and
# a 16bpp fill is the one that wants a word every clock, so this is where the
# port itself is the limit rather than either engine.
rom("fill_three640_16bpp_spr", 3).asm(FILL_16BPP + """
        xreg    1, 0, 1, 4, 0, $0200, 16, 2, 0, 0
        .segment SPRITES, at=$0200, in=XRAM
.for i in range(16)
        int16([i * 38, 100])
        .word   images + i % 4 * (second - images)
        uint8([4, 0])
.end
        .segment IMAGES, at=$A000, in=XRAM
images: uint16(words(16 * 16, first=5))
        uint32(mode4_meta(16))
second:
.for im in range(1, 4)
        uint16(words(16 * 16, first=im * 47 + 5))
        uint32(mode4_meta(16))
.end
        .segment CODE
""")

# Mode 6, the pointer, over a 4 bpp bitmap the pointer is drawn across. The
# program maps the tablet and asks for a shape in its control byte; the test
# puts the pointer on the canvas. With sprites, the address of an array, the
# shape is the program's own, the sprite before it in the array; without,
# the system's.


def picture(rows):
    """4 bits a pixel from rows of hex digits, the left pixel high."""
    return bytes.fromhex("".join(rows.split()))


# The bitmap: 160x120 of blue and grey squares 8 pixels across, the built-in
# palette's 4 and 8.
MODE6_CHECKS = bytes(0x44 if (column // 4 + row // 8) % 2 else 0x88
                     for row in range(120) for column in range(80))

# The program's pointer: a white frame, clear inside, with a red pixel at 3,2,
# its hot spot, and a green block in its top right corner that shows which way
# up it is.
MODE6_FRAME = picture("""
    1111111111111111
    1000000000003331
    1002000000003331
    1000000000003331
    1000000000000001
    1000000000000001
    1000000000000001
    1000000000000001
    1000000000000001
    1000000000000001
    1000000000000001
    1000000000000001
    1000000000000001
    1000000000000001
    1000000000000001
    1111111111111111
""")


def mode6(name, canvas, shape, sprites=None):
    rom(name, canvas).asm("""
        xreg    1, 0, 1, 3, 2, $0100, 0, 0, 0
        xreg    0, 0, 3, tablet
        store   RIA_ADDR0, <tablet
        store   RIA_ADDR0+1, >tablet
        store   RIA_RW0, shape
    .if sprites
        xreg    1, 0, 1, 6, sprites
    .end
        .segment CONFIG, at=$0100, in=XRAM
        mode3_config 0, 0, 160, 120, $2000
        .segment PIXELS, at=$2000, in=XRAM
        .byte   MODE6_CHECKS
    .if sprites
        .segment POINTERS, at=sprites, in=XRAM
    ; 16x16 at 4 bpp, its hot spot 3,2.
        int16([3, 2])
        .word   frame, colors
        .byte   $33, 2
    ; The same doubled, its hot spot in the middle of the pixels drawn.
        int16([8, 8])
        .word   frame, colors
        .byte   $33, 2 | MODE5_HDBL | MODE5_VDBL
      .if sprites + 30 <= $10000
    ; 8x8 at 8 bpp, flipped both ways, so its red edges show at the bottom and
    ; the right. Its hot spot is the bottom right corner drawn.
        int16([7, 7])
        .word   corner, $FFFF
        .byte   $11, 3 | MODE5_HFLIP | MODE5_VFLIP
      .end
        .segment FRAME, at=$E100, in=XRAM
    frame:
        .byte   MODE6_FRAME
        .segment CORNER, at=$E180, in=XRAM    ; its top row and left column are red
    corner:
        .byte   [9 if row == 0 or column == 0 else 0 for row in range(8) for column in range(8)]
        .segment COLORS, at=$E200, in=XRAM
    colors:                         ; clear, white, red, green
        uint16([0, $FFFF, $003F, $07E0, [OPAQUE] * 12])
    .end
        .segment TABLET, at=$FF10, in=XRAM
    tablet:
        .segment CODE
    """)


mode6("mode6_custom", 1, 1, 0xE000)
mode6("mode6_custom_dbl", 1, 2, 0xE000)
mode6("mode6_custom_flip", 1, 3, 0xE000)
# The array ends at the last byte of XRAM: its second sprite, at $FFF6,
# is the last there is room for.
mode6("mode6_custom_end", 1, 2, 0xFFEC)
# One past it, at $10000, draws nothing.
mode6("mode6_custom_past", 1, 3, 0xFFEC)
# The system's shapes, at each canvas width's size.
mode6("mode6_system320", 1, 4)
mode6("mode6_system640", 3, 9)


def main():
    args = ap.parse_args()
    # The table names every ROM written here and no other, so no fixture is
    # made that no test reads.
    table = {}
    for line in args.table.read_text().splitlines():
        if line.strip() and not line.startswith("#"):
            name, *rest = line.split()
            table[name] = " ".join(rest)
    unread = sorted(set(ROMS) - set(table))
    unmade = sorted(set(table) - set(ROMS))
    if unread or unmade:
        sys.exit(f"vidmodes: {args.table.name} lacks {unread}, "
                 f"and names no ROM for {unmade}")
    args.out.mkdir(parents=True, exist_ok=True)
    manifest = []
    for name, (p, canvas) in sorted(ROMS.items()):
        p.asm("        stp")
        p.write(args.out / f"{name}.rp6502")
        width, height = CANVAS_SIZE[canvas]
        manifest.append(f"{name} {width} {height} {table[name]}\n")
    if args.emit_manifest:
        build.write_text(args.emit_manifest, "".join(manifest))


main()
