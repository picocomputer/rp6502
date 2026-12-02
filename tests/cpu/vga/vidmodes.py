#!/usr/bin/env python3
# Copyright (c) 2026 Rumbledethumps
#
# SPDX-License-Identifier: BSD-3-Clause

import argparse
from pathlib import Path

import build
from rp6502_asm import Asm

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("--out", type=Path, required=True,
                help="directory to write the corpus into")
ap.add_argument("--table", type=Path, required=True,
                help="fixtures.txt: one line per ROM, its name, the CRC of "
                     "its frame and how the tests read it")
ap.add_argument("--emit-manifest", type=Path,
                help="one line per ROM: name width height, then the table's")
ARGS = ap.parse_args()
OUT = ARGS.out
OUT.mkdir(parents=True, exist_ok=True)

CANVAS_SIZE = {0: (640, 480), 1: (320, 240), 2: (320, 180),
               3: (640, 480), 4: (640, 360), 5: (320, 200), 6: (640, 400)}
MANIFEST = []


def note(name, canvas):
    MANIFEST.append((name, *CANVAS_SIZE[canvas]))


def say(p, text):
    for ch in text.encode("latin-1"):
        wait = p.local("say")
        p.lda_imm(ch)
        p.symbol(wait)
        p.bit_abs(0xFFE0)
        p.bpl(wait)
        p.sta_abs(0xFFE1)


def prog(canvas, progs, speak=None, stop=True):
    p = Asm()
    if speak:
        say(p, speak)
    p.xreg(1, 0, 0, canvas)
    for words in progs:
        p.xreg(1, 0, 1, *words)
    if stop:
        p.stp()
    return p


def rom(name, canvas, progs, xram_chunks, speak=None):
    p = prog(canvas, progs, speak)
    for addr, data in xram_chunks:
        p.rom.add_binary_data(data, 0x10000 + addr)
    note(name, canvas)
    p.write(OUT / f"{name}.rp6502")


def le16(*vals):
    b = bytearray()
    for v in vals:
        b.extend(((v & 0xFFFF) & 0xFF, (v & 0xFFFF) >> 8))
    return b


def mode3(name, canvas, attr, bpp, w, h, x, y, xram_pal,
          x_wrap=False, y_wrap=False, config_ptr=0x0100, pal_ptr=0x0200,
          data_ptr=0x0800, data=None):
    if not xram_pal:
        pal_ptr = 0xFFFF
    cfg = bytearray((1 if x_wrap else 0, 1 if y_wrap else 0)) \
        + le16(x, y, w, h, data_ptr, pal_ptr)
    bm = data if data is not None else bytes(
        (i * 13 + 7) & 0xFF for i in range(((w * bpp + 7) // 8) * h))
    chunks = [(config_ptr, cfg), (data_ptr, bm)]
    if xram_pal:
        chunks.append((pal_ptr, le16(*((0x0020 | (i * 2657))
                                       for i in range(1 << bpp)))))
    rom(name, canvas, [(3, attr, config_ptr, 0, 0, 0)], chunks)


def mode1(name, canvas, attr, wchars, hchars, x, y, xram_pal, xram_font,
          x_wrap=False, y_wrap=False, pal_ptr=0x0200, config_ptr=0x0100):
    fmt = attr & 7
    fh = 16 if attr & 8 else 8
    if not xram_pal:
        pal_ptr = 0xFFFF
    font_ptr = 0x4000 if xram_font else 0xFFFF
    data_ptr = 0x0800
    cfg = bytearray((1 if x_wrap else 0, 1 if y_wrap else 0)) \
        + le16(x, y, wchars, hchars, data_ptr, pal_ptr, font_ptr)
    cells = bytearray()
    for i in range(wchars * hchars):
        glyph = ord("A") + i % 60
        if fmt == 0:
            cells.append(glyph)
        elif fmt in (1, 2):
            cells.extend((glyph, (i * 3 + 1) & 0xFF))
        elif fmt == 3:
            cells.extend((glyph, (i * 5 + 1) & 0xFF, (i * 11 + 2) & 0xFF))
        else:
            cells.append(glyph)
            cells.append(i & 0xFF)  # VGA ignores the attributes byte.
            cells += le16(0x0020 | (i * 3141), 0x0020 | (i * 2718 + 9))
    chunks = [(config_ptr, cfg), (data_ptr, cells)]
    if xram_pal:
        entries = 2 if fmt == 0 else (256 if fmt == 3 else 16)
        chunks.append((pal_ptr, le16(*((0x0020 | (i * 2657 + 5))
                                       for i in range(entries)))))
    if xram_font:
        chunks.append((0x4000, bytes((i * 7 + 3) & 0xFF
                                     for i in range(256 * fh))))
    rom(name, canvas, [(1, attr, config_ptr, 0, 0, 0)], chunks)


MODE2_TILES = 6


def mode2_map(wt, ht):
    return bytes((i * 5 + 2) % MODE2_TILES for i in range(wt * ht))


MODE2_CUSTOM = 0x1000
MODE2_HDBL = 0x2000
MODE2_VDBL = 0x4000


def mode2_size(w, h):
    return MODE2_CUSTOM | (w // 4 - 1) << 4 | (h // 4 - 1) << 8


def mode2_tiles(attr):
    bpp = 1 << (attr & 3)
    if attr & MODE2_CUSTOM:
        w = ((attr >> 4 & 15) + 1) * 4
        h = ((attr >> 8 & 15) + 1) * 4
        mem_size = (w * bpp + 7) // 8 * h
    else:
        tile_size = 16 if attr & 8 else 8
        mem_size = tile_size * bpp // 8 * tile_size
    return bytes((t // mem_size * 31 + t % mem_size * 7 + 3) & 0xFF
                 for t in range(MODE2_TILES * mem_size))


def mode2(name, canvas, attr, wt, ht, x, y, x_wrap, y_wrap, xram_pal,
          pal_ptr=0x0200, tile_ptr=0x4000):
    bpp = 1 << (attr & 3)
    if not xram_pal:
        pal_ptr = 0xFFFF
    data_ptr = 0x0800
    cfg = bytearray((1 if x_wrap else 0, 1 if y_wrap else 0)) \
        + le16(x, y, wt, ht, data_ptr, pal_ptr, tile_ptr)
    tiles = mode2_tiles(attr)
    chunks = [(0x0100, cfg), (data_ptr, mode2_map(wt, ht))]
    # A tile set may run off the end of XRAM. The tiles that do are never
    # read, so only the part that fits is written.
    head = min(len(tiles), 0x10000 - tile_ptr)
    chunks.append((tile_ptr, tiles[:head]))
    if head < len(tiles):
        chunks.append((0, tiles[head:]))
    if xram_pal:
        chunks.append((pal_ptr, le16(*((0x0020 | (i * 2657))
                                      for i in range(1 << bpp)))))
    rom(name, canvas, [(2, attr, 0x0100, 0, 0, 0)], chunks)


def mode5(name, canvas, attr, plane, sprites, n_pals=1,
          extra_progs=(), extra_chunks=(), desc_ptr=0x0100):
    bpp = 1 << (attr & 3)
    size = 8 << ((attr >> 3) & 7)
    dsize = size * (size * bpp // 8)
    img_base = 0x4000
    # The palettes start at $0400, clear of the descriptors at $0100: eight
    # bytes a sprite here, ten in mode5c, which reach $0400 after 76 sprites.
    pal_base = 0x0400
    cfg = bytearray()
    for x, y, im, ps in sprites:
        if ps is None:
            pptr = 0xFFFF
        elif ps == "odd":
            pptr = pal_base + 1
        elif ps == "half":
            pptr = pal_base + 2
        else:
            pptr = pal_base + ps * 0x400
        cfg += le16(x, y, img_base + im * dsize, pptr)
    chunks = [(desc_ptr, cfg)]
    for im in range(max(s[2] for s in sprites) + 1):
        chunks.append((img_base + im * dsize,
                       bytes((im * 47 + t * 13 + 5) & 0xFF
                             for t in range(dsize))))
    # A palette is followed by one more transparent entry, which a sprite
    # whose palette starts a halfword in reads as its last color. XRAM
    # holds whatever the last ROM left there, so it is written here.
    for pn in range(n_pals):
        chunks.append((pal_base + pn * 0x400,
                       le16(0, *((0x0020 | ((i * 2657 + pn * 97) & 0xFFFF))
                                 for i in range(1, 1 << bpp)), 0)))
    chunks += list(extra_chunks)
    rom(name, canvas,
        list(extra_progs)
        + [(5, attr, desc_ptr, len(sprites), plane, 0, 0)],
        chunks)


MODE5_HFLIP = 0x10
MODE5_VFLIP = 0x20
MODE5_HDBL = 0x40
MODE5_VDBL = 0x80
MODE5_ALL4 = MODE5_HFLIP | MODE5_VFLIP | MODE5_HDBL | MODE5_VDBL


def mode5c_image(im, w, h, bpp):
    return bytes((im * 47 + t * 13 + 5) & 0xFF
                 for t in range((w * bpp + 7) // 8 * h))


def mode5c_palette(pn):
    return le16(0, *((0x0020 | ((i * 2657 + pn * 97) & 0xFFFF))
                     for i in range(1, 256)))


def mode5c(name, canvas, plane, images, sprites, n_pals=1, extra_progs=(),
           extra_chunks=(), desc_ptr=0x0100, attr=0x38, img_base=0x4000,
           pal_base=0x0400, data=()):
    # An image is (w, h, bpp) at the next free byte from img_base, or
    # (w, h, bpp, addr). A sprite's palette is None for the builtin one,
    # "odd" for a halfword pointer, a palette number, or ("at", pointer).
    # data maps an image number to its bytes in place of the formula.
    data = dict(data)
    assert desc_ptr >= 0x0800 or desc_ptr + 10 * len(sprites) <= pal_base
    chunks = []
    iptrs = []
    dims = []
    at = img_base
    for im, spec in enumerate(images):
        w, h, bpp = spec[:3]
        addr = spec[3] if len(spec) > 3 else at
        img = data[im] if im in data else mode5c_image(im, w, h, bpp)
        assert len(img) == (w * bpp + 7) // 8 * h
        if addr + len(img) <= 0x10000:
            chunks.append((addr, img))
        if len(spec) == 3:
            at += len(img)
        iptrs.append(addr)
        dims.append((w, h, bpp))
    cfg = bytearray()
    for x, y, im, ps, opt in sprites:
        if ps is None:
            pptr = 0xFFFF
        elif ps == "odd":
            pptr = pal_base + 1
        elif isinstance(ps, tuple):
            pptr = ps[1]
        else:
            pptr = pal_base + ps * 0x400
        w, h, bpp = dims[im]
        cfg += le16(x, y, iptrs[im], pptr)
        cfg += bytes((((h // 4 - 1) << 4) | (w // 4 - 1),
                      opt | (bpp.bit_length() - 1)))
    chunks.insert(0, (desc_ptr, cfg))
    for pn in range(n_pals):
        chunks.append((pal_base + pn * 0x400, mode5c_palette(pn)))
    chunks += list(extra_chunks)
    rom(name, canvas,
        list(extra_progs)
        + [(5, attr, desc_ptr, len(sprites), plane, 0, 0)],
        chunks)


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
    # <name> draws with the sprites' flags, and <name>_ref draws the same
    # picture from images transformed here, with the flags clear.
    mode5c(name, canvas, plane, images, sprites, **kw)
    ref_images = []
    ref_sprites = []
    data = {}
    made = {}
    for x, y, im, ps, opt in sprites:
        flags = opt & 0xF0
        if (im, flags) not in made:
            w, h, bpp = images[im][:3]
            rows = img_rows(mode5c_image(im, w, h, bpp), w, h, bpp)
            if flags & MODE5_HFLIP:
                rows = img_hflip(rows)
            if flags & MODE5_VFLIP:
                rows = img_vflip(rows)
            if flags & MODE5_HDBL:
                rows = img_hdbl(rows)
            if flags & MODE5_VDBL:
                rows = img_vdbl(rows)
            made[(im, flags)] = len(ref_images)
            data[len(ref_images)] = img_pack(rows, bpp)
            ref_images.append((len(rows[0]), len(rows), bpp))
        ref_sprites.append((x, y, made[(im, flags)], ps, opt & 0x0F))
    mode5c(name + "_ref", canvas, plane, ref_images, ref_sprites,
           data=data, **kw)


def mode4(name, canvas, plane, log_size, sprites,
          extra_progs=(), extra_chunks=(), img_base=0x6000):
    # Each image is followed by a 32-bit metadata word per row, which is read
    # only for a sprite whose descriptor has a nonzero metadata byte. Even rows
    # hold a span from texel 2 up to but not including texel size - 2, and a
    # texel in it is drawn only when its alpha bit is set. Odd rows hold a
    # span of the whole row and set bit 31, so the row's texels are drawn
    # without the alpha test.
    size = 1 << log_size
    stride = size * size * 2 + size * 4
    # The images start at $6000 because these fixtures place mode 3 bitmaps
    # of up to 15,000 bytes at $2000, and the largest ends past $4000.
    cfg = bytearray()
    for x, y, im, meta in sprites:
        cfg += le16(x, y, img_base + im * stride)
        cfg += bytes((log_size, 1 if meta else 0))
    chunks = [(0x0100, cfg)]
    for im in range(max(s[2] for s in sprites) + 1):
        img = le16(*(((im * 47 + t * 13 + 5) & 0xFFFF)
                     for t in range(size * size)))
        meta = bytearray()
        for r in range(size):
            if r & 1:
                word = (1 << 31) | size
            else:
                word = (2 << 16) | (size - 2)
            meta += word.to_bytes(4, "little")
        chunks.append((img_base + im * stride, img + meta))
    chunks += list(extra_chunks)
    rom(name, canvas,
        list(extra_progs) + [(4, 0, 0x0100, len(sprites), plane, 0, 0)],
        chunks)


def mode4a(name, canvas, plane, log_size, sprites,
           extra_progs=(), extra_chunks=(), img_base=0x6000):
    # A transform is the six signed 8.8 fixed-point matrix words in the
    # order a00, a01, b0, a10, a11, b1.
    size = 1 << log_size
    stride = size * size * 2
    # The images start at $6000 because one of these fixtures places a
    # 12,000-byte mode 3 bitmap at $2000, which ends past $4000.
    cfg = bytearray()
    for tr, x, y, im in sprites:
        cfg += le16(*tr)
        cfg += le16(x, y, img_base + im * stride)
        cfg += bytes((log_size, 0))
    chunks = [(0x0100, cfg)]
    for im in range(max(s[3] for s in sprites) + 1):
        chunks.append((img_base + im * stride,
                       le16(*(((im * 47 + t * 13 + 5) & 0xFFFF)
                              for t in range(size * size)))))
    chunks += list(extra_chunks)
    rom(name, canvas,
        list(extra_progs) + [(4, 1, 0x0100, len(sprites), plane, 0, 0)],
        chunks)


def composite(name):
    # Bit 5 of a color is the alpha bit and makes the color opaque when set,
    # so the plane 2 cells have opaque foregrounds and transparent
    # backgrounds.
    cfg3 = bytearray((0, 0)) + le16(10, 20, 200, 100, 0x0800, 0xFFFF)
    bm = bytes((i * 13 + 7) & 0xFF for i in range(200 * 100))
    cfg2 = bytearray((0, 0)) + le16(60, 50, 20, 8, 0x6000, 0xFFFF, 0x6100)
    tmap = bytes((i * 3 + 1) % 4 for i in range(20 * 8))
    tiles = bytes((t * 37 + 5) & 0xFF for t in range(4 * 8))
    cfg1 = bytearray((0, 0)) + le16(80, 60, 10, 3, 0x6800, 0xFFFF, 0xFFFF)
    cells = bytearray()
    for i in range(30):
        cells.append(ord("A") + i % 60)
        cells.append(i & 0xFF)  # VGA ignores the attributes byte.
        cells += le16(0x0020 | (i * 3141), (i * 2718 + 9) & 0xFFDF)
    rom(name, 1,
        [(3, 3, 0x0100, 0, 0, 0), (2, 0, 0x0110, 1, 0, 0),
         (1, 12, 0x0120, 2, 0, 0)],
        [(0x0100, cfg3), (0x0110, cfg2), (0x0120, cfg1),
         (0x0800, bm), (0x6000, tmap), (0x6100, tiles), (0x6800, cells)])


def bands(name):
    cfg2 = bytearray((0, 0)) + le16(-5, 0, 20, 14, 0x0600, 0xFFFF, 0x4000)
    cfg3 = bytearray((0, 0)) + le16(60, 60, 160, 72, 0x8000, 0xFFFF)
    cfg1 = bytearray((0, 0)) + le16(40, 100, 24, 10, 0x0800, 0xFFFF, 0xFFFF)
    cfg4 = bytearray((0, 0)) + le16(170, 136, 8, 5, 0x0B00, 0xFFFF, 0x5000)
    cells = bytearray()
    for i in range(24 * 10):
        cells.extend((ord("A") + i % 60, (i * 5 + 1) & 0xFF,
                      (i * 11 + 2) & 0xFF))
    rom(name, 1,
        [(2, 8, 0x0100, 0, 0, 224), (3, 3, 0x0110, 0, 64, 128),
         (1, 3, 0x0120, 1, 112, 176), (2, 10, 0x0130, 2, 144, 208)],
        [(0x0100, cfg2), (0x0110, cfg3), (0x0120, cfg1), (0x0130, cfg4),
         (0x0600, mode2_map(20, 14)), (0x0800, cells),
         (0x0B00, mode2_map(8, 5)),
         (0x4000, mode2_tiles(8)), (0x5000, mode2_tiles(10)),
         (0x8000, bytes((i * 13 + 7) & 0xFF for i in range(160 * 72)))])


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
# A tile pointer high enough that the last tiles are addressed past the end of
# XRAM. Those tiles are not drawn, in the renderer and in mode2.sv alike, and
# the renderer never reads past the array.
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
mode2("mode2_tileoob", 1, 0x002, 20, 10, 5, 5, False, False, True,
      tile_ptr=0xFF80)

composite("mode2_composite")
bands("prog_bands")

mode5("mode5_8x8", 1, 3, 0, [
    (10, 20, 0, 0), (14, 24, 1, 0),
    (-3, 60, 0, 0), (314, 90, 1, 0),
    (100, -4, 0, 0), (200, 236, 1, 0),
    (400, 50, 0, None),
    (40, 100, 0, "odd"),
])
mode5("mode5_16x16", 1, 9, 0, [
    (30, 40, 0, 0), (60, 50, 1, "half"), (90, 60, 0, 0),
], extra_progs=[(3, 3, 0x01A0, 0, 0, 0)],
    extra_chunks=[
        (0x01A0, bytearray((0, 0)) + le16(20, 30, 80, 60, 0x2000, 0xFFFF)),
        (0x2000, bytes((i * 13 + 7) & 0xFF for i in range(80 * 60))),
])
mode5("mode5_32x32", 3, 18, 0, [
    (50, 50, 0, 0), (300, 120, 1, 1), (620, 200, 0, 0),
], n_pals=2,
    extra_progs=[(1, 0, 0x01A0, 2, 0, 0)],
    extra_chunks=[
        (0x01A0, bytearray((0, 0))
         + le16(250, 100, 12, 4, 0x2000, 0xFFFF, 0xFFFF)),
        (0x2000, bytes(ord("A") + i % 60 for i in range(12 * 4))),
])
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
], extra_progs=[(3, 3, 0x01A0, 0, 0, 0)],
    extra_chunks=[
        (0x01A0, bytearray((0, 0)) + le16(20, 30, 80, 60, 0x2000, 0xFFFF)),
        (0x2000, bytes((i * 13 + 7) & 0xFF for i in range(80 * 60))),
])
mode4("mode4_32", 3, 1, 5, [
    (100, 80, 0, True), (620, 300, 1, False),
], extra_progs=[(3, 2, 0x01A0, 0, 0, 0)],
    extra_chunks=[
        (0x01A0, bytearray((0, 0)) + le16(60, 40, 200, 150, 0x2000, 0xFFFF)),
        (0x2000, bytes((i * 13 + 7) & 0xFF
                       for i in range((200 * 4 + 7) // 8 * 150))),
])
# A pair for test_modes' affine_identity_matches_plain. The identity matrix
# maps the sprite onto the image 1:1, so the affine blit has to land every
# texel where the plain blit does. Both generators build image 0 from the
# same formula, and the plain sprite reads no metadata.
mode4a("mode4a_same", 1, 0, 4, [
    ((0x100, 0, 0, 0, 0x100, 0), 40, 50, 0),
])
mode4("mode4_same", 1, 0, 4, [
    (40, 50, 0, False),
])
mode4a("mode4a_rot", 1, 0, 5, [
    ((0x0DD, 0x080, 0x300, -0x080 & 0xFFFF, 0x0DD, 0x200), 60, 60, 0),
    ((0x080, 0, 0, 0, 0x080, 0), 150, 80, 1),
    ((0x200, 0, 0x300, 0, 0x200, 0x300), 240, 100, 0),
])
def stress(name):
    cfg3 = bytearray((0, 1)) + le16(0, 0, 640, 24, 0x8000, 0xFFFF)
    bm = bytes((i * 13 + 7) & 0xFF for i in range(640 * 24))
    m4c = bytearray()
    for i in range(6):
        m4c += le16(i * 100, 20 + i, 0x4000) + bytes((6, 0))
    m5c = bytearray()
    for i in range(4):
        m5c += le16(50 + i * 150, 30 + i * 8, 0x6000, 0x0200)
    cfg1 = bytearray((0, 0)) + le16(250, 100, 12, 4, 0x0300, 0xFFFF,
                                    0xFFFF)
    cells = bytes(ord("A") + i % 60 for i in range(48))
    rom(name, 3,
        [(3, 3, 0x01A0, 0, 0, 0),
         (4, 0, 0x0100, 6, 0, 0, 0),
         (5, 18, 0x0140, 4, 1, 0, 0),
         (1, 0, 0x01C0, 2, 0, 0)],
        [(0x0100, m4c), (0x0140, m5c), (0x01A0, cfg3), (0x01C0, cfg1),
         (0x0200, le16(0, *((0x0020 | (i * 2657))
                            for i in range(1, 16)))),
         (0x0300, cells),
         (0x4000, le16(*(((t * 13 + 5) & 0xFFFF)
                         for t in range(64 * 64)))),
         (0x6000, bytes((t * 7 + 3) & 0xFF for t in range(512))),
         (0x8000, bm)])


mode4a("mode4a_clip", 3, 0, 4, [
    ((0x100, 0, 0, 0, 0x100, 0), -7, 30, 0),
    ((0x100, 0, 0, 0, 0x100, 0), 630, 90, 1),
], extra_progs=[(3, 3, 0x01A0, 0, 0, 0)],
    extra_chunks=[
        (0x01A0, bytearray((0, 0)) + le16(10, 20, 120, 100, 0x2000, 0xFFFF)),
        (0x2000, bytes((i * 13 + 7) & 0xFF for i in range(120 * 100))),
])
mode4("mode4_odd", 1, 0, 3, [
    (20, 30, 0, False), (120, 60, 1, True), (-4, 150, 0, True),
], img_base=0x6001)
mode4a("mode4a_odd", 1, 0, 4, [
    ((0x0DD, 0x080, 0x300, -0x080 & 0xFFFF, 0x0DD, 0x200), 60, 60, 0),
    ((0x100, 0, 0, 0, 0x100, 0), 180, 90, 1),
], img_base=0x6001)

stress("sprite_stress")

mode5("mode5_1bpp128", 1, 32, 0, [
    (10, 40, 0, 0), (200, -30, 0, 0), (-60, 100, 0, None),
], desc_ptr=0x0102)
mode5("mode5_4bpp256", 3, 42, 0, [(30, -60, 0, 0)])

d = bytearray()
d += le16(5, 5, 0x1000) + bytes((0, 0))
d += le16(6, 6, 0x1000) + bytes((0, 0))
d += le16(7, 7, 0x1000) + bytes((0, 0))
d += le16(100, 30, 0x4000) + bytes((7, 1))
d += le16(0, 239, 0x2000) + bytes((16, 0))
m7 = le16(*(((t * 13 + 5) & 0xFFFF) for t in range(128 * 128)))
m7meta = bytearray()
for r in range(128):
    m7meta += (((1 << 31) | 128) if r & 1
               else ((2 << 16) | 126)).to_bytes(4, "little")
rom("mode4_sizes", 1, [(4, 0, 0x0102, 5, 0, 0, 0)],
    [(0x0102, d),
     (0x1000, le16(0x1234 | 0x20, 0x0FF5)),
     (0x2000, le16(*(((t * 11 + 9) & 0xFFFF) for t in range(640)))),
     (0x4000, m7 + m7meta)])

d = bytearray()
d += le16(0x100, 0, 0, 0, 0x100, 0) + le16(30, 40, 0x1000)     + bytes((3, 0))
d += le16(0x0DD, 0x080, 0, -0x080 & 0xFFFF, 0x0DD, 0x2000) \
    + le16(170, 100, 0x8000) + bytes((7, 0))
rom("mode4a_sizes", 1, [(4, 1, 0x0102, 2, 0, 0, 0)],
    [(0x0102, d),
     (0x1000, le16(*(((t * 13 + 5) & 0xFFFF) for t in range(64)))),
     (0x8000, le16(*(((t * 5 + 11) & 0xFFFF) for t in range(16384))))])

mode5("sprite_overrun", 1, 27, 0,
      [(i * 3, 40, 0, 0) for i in range(100)], desc_ptr=0x0800)

# One sprite alone on its row, and a long list with one sprite on the
# row. The sprite on the row is the list's last, so a walk past the others
# that costs too much leaves no time to draw it, and the picture shows it.
# Mode 4's lists are long enough that a few clocks more a sprite passed over
# would overrun the two lines a 320 wide row has.
mode5("mode5_on32", 1, 17, 0, [(30, 40, 0, 0)])
mode4a("mode4a_offrow", 1, 0, 4,
       [((0x100, 0, 0, 0, 0x100, 0), i * 3, -100, 0) for i in range(500)]
       + [((0x100, 0, 0, 0, 0x100, 0), 30, 40, 0)])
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
], extra_progs=[(3, 3, 0x01A0, 0, 0, 0)],
    extra_chunks=[
        (0x01A0, bytearray((0, 0)) + le16(560, 20, 80, 100, 0x2000, 0xFFFF)),
        (0x2000, bytes((i * 13 + 7) & 0xFF for i in range(80 * 100))),
])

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
# inside it and are what its words there read as. The image at $FFF2 is one
# byte past the end of XRAM and draws nothing.
pal8 = mode5c_palette(3)
pal4 = le16(0, *((0x0020 | ((i * 2657 + 4 * 97) & 0xFFFF))
                 for i in range(1, 16)))
mode5c("mode5c_pal", 1, 0,
       [(8, 8, 8), (8, 8, 4), (4, 4, 1), (4, 4, 8, 0xFFF0), (4, 4, 8, 0xFFF2)],
       [(10, 10, 0, ("at", 0xFE00), 0), (30, 10, 0, ("at", 0xFE02), 0),
        (50, 10, 0, ("at", 0xFFE0), 0),
        (70, 10, 1, ("at", 0xFFC0), 0), (90, 10, 1, ("at", 0xFFE2), 0),
        (110, 10, 2, None, 0), (120, 10, 2, ("at", 0xFFFC), 0),
        (130, 10, 2, ("at", 0xFFFE), 0),
        (150, 10, 3, 0, 0), (160, 10, 4, 0, 0)],
       extra_chunks=[(0xFE00, pal8[:0x1C0]), (0xFFC0, pal4),
                     (0xFFE0, pal8[0x1E0:0x1F0])])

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
mode5c("mode5c_planes", 1, 1, [(32, 32, 4), (16, 16, 8)],
       [(100, 50, 0, 0, MODE5_HFLIP),
        (150, 60, 1, 0, MODE5_HDBL | MODE5_VDBL)],
       extra_progs=[(5, 27, 0x0200, 2, 0, 0, 0)],
       extra_chunks=[(0x0200, le16(10, 40, 0x8000, 0x0400)
                      + le16(220, 40, 0x8000, 0x0400)),
                     (0x8000, mode5c_image(2, 64, 64, 8))])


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


def mode0mix(name, canvas, plane, begin, end):
    cfg = bytearray((0, 0)) + le16(20, 10, 200, 150, 0x0800, 0xFFFF)
    rom(name, canvas,
        [(3, 3, 0x0100, 0, 0, 0), (0, plane, begin, end)],
        [(0x0100, cfg),
         (0x0800, bytes((i * 13 + 7) & 0xFF for i in range(200 * 150)))],
        speak=MODE0_SAY)


mode0mix("mode0_overlay", 3, 1, 32, 464)
mode0mix("mode0_win360", 4, 1, 0, 0)
mode0mix("mode0_win240", 1, 1, 0, 0)
mode0mix("mode0_win200", 5, 1, 0, 0)

p = prog(4, [(3, 3, 0x0100, 0, 0, 0)], speak=MODE0_SAY, stop=False)
p.xreg(1, 0, 0, 0)
p.stp()
cfg = bytearray((0, 0)) + le16(20, 10, 200, 150, 0x0800, 0xFFFF)
p.rom.add_binary_data(cfg, 0x10000 + 0x0100)
p.rom.add_binary_data(bytes((i * 13 + 7) & 0xFF for i in range(200 * 150)),
                      0x10000 + 0x0800)
# The manifest records canvas 0 because the program ends on the console
# canvas, and a suite captures the canvas the program ends on.
note("mode0_return", 0)
p.write(OUT / "mode0_return.rp6502")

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
p = Asm()
say(p, SESSION)
p.stp()
note("mode0_session", 0)
p.write(OUT / "mode0_session.rp6502")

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
    rom(name, canvas, [(0, 0, 0, 0)], [], speak=text)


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
    p = prog(canvas, [(0, 0, 0, 0)], stop=False)
    say(p, mode0smooth_text(width))
    frame, tick = p.local("frame"), p.local("tick")
    p.ldx_imm(24)
    p.symbol(frame)
    p.lda_abs(0xFFE3)
    p.symbol(tick)
    p.cmp_abs(0xFFE3)
    p.beq(tick)
    p.dex()
    p.bne(frame)
    say(p, scroll)
    p.stp()
    note(name, canvas)
    p.write(OUT / f"{name}.rp6502")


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
# 640-wide line can ask for: 128 palette words and 640 pixels apiece.
cfg_a = bytearray((0, 0)) + le16(0, 0, 640, 16, 0x1000, 0x0200)
cfg_b = bytearray((0, 0)) + le16(0, 0, 640, 16, 0x3800, 0x0400)
cfg_c = bytearray((0, 0)) + le16(0, 0, 640, 16, 0x6000, 0x0600)
rom("fill_three640", 3,
    [(3, 3, 0x0100, 0, 0, 0), (3, 3, 0x0140, 1, 0, 0),
     (3, 3, 0x0180, 2, 0, 0)],
    [(0x0100, cfg_a), (0x0140, cfg_b), (0x0180, cfg_c),
     (0x1000, bytes((i * 13 + 7) & 0xFF for i in range(640 * 16))),
     (0x3800, bytes((i * 11 + 3) & 0xFF for i in range(640 * 16))),
     (0x6000, bytes((i * 7 + 1) & 0xFF for i in range(640 * 16))),
     (0x0200, le16(*((0x0020 | (i * 2657)) for i in range(256)))),
     (0x0400, le16(*(((i & 1) << 5 | (i * 1031 + 5)) for i in range(256)))),
     (0x0600, le16(*(((i >> 1 & 1) << 5 | (i * 733 + 9))
                     for i in range(256))))])

# Three 80-column 8bpp text planes with XRAM palettes, every cell of every
# plane on the line: the fill the pico's three-plane test runs.
def text_cells(w, h, k):
    cells = bytearray()
    for i in range(w * h):
        cells.extend((ord("A") + i % 60, (i * 5 + 1 + k) & 0xFF,
                      (i * 11 + 2 + k) & 0xFF))
    return cells
cfg_a = bytearray((0, 0)) + le16(0, 0, 80, 4, 0x1000, 0x0200, 0xFFFF)
cfg_b = bytearray((0, 0)) + le16(0, 0, 80, 4, 0x1400, 0x0400, 0xFFFF)
cfg_c = bytearray((0, 0)) + le16(0, 0, 80, 4, 0x1800, 0x0600, 0xFFFF)
rom("text_three640", 3,
    [(1, 3, 0x0100, 0, 0, 0), (1, 3, 0x0140, 1, 0, 0),
     (1, 3, 0x0180, 2, 0, 0)],
    [(0x0100, cfg_a), (0x0140, cfg_b), (0x0180, cfg_c),
     (0x1000, text_cells(80, 4, 0)), (0x1400, text_cells(80, 4, 7)),
     (0x1800, text_cells(80, 4, 13)),
     (0x0200, le16(*((0x0020 | (i * 2657 + 5)) for i in range(256)))),
     (0x0400, le16(*(((i & 1) << 5 | (i * 1031 + 5)) for i in range(256)))),
     (0x0600, le16(*(((i >> 1 & 1) << 5 | (i * 733 + 9))
                     for i in range(256))))])

# The console over two of those text planes, which wrap so they are on
# every line: all three take glyphs from the one font store.
cfg_a = bytearray((0, 1)) + le16(0, 0, 80, 4, 0x1000, 0x0200, 0xFFFF)
cfg_b = bytearray((0, 1)) + le16(0, 0, 80, 4, 0x1400, 0x0400, 0xFFFF)
rom("text_term640", 3,
    [(1, 3, 0x0100, 0, 0, 0), (1, 3, 0x0140, 1, 0, 0), (0, 2, 0, 0)],
    [(0x0100, cfg_a), (0x0140, cfg_b),
     (0x1000, text_cells(80, 4, 0)), (0x1400, text_cells(80, 4, 7)),
     (0x0200, le16(*((0x0020 | (i * 2657 + 5)) for i in range(256)))),
     (0x0400, le16(*(((i & 1) << 5 | (i * 1031 + 5)) for i in range(256))))],
    speak=MODE0_LINES + "\33[?25l\33[5;1H\33[4:3;58;5;10m" + "0123456789" * 8)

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
    bm = bytes((i * 13 + 7) & 0xFF for i in range(((w * bpp + 7) // 8) * h))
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


def nothing_draws(name):
    """Layers that draw nothing, each in a band of scanlines of one plane, and
    one band between them that draws, so the picture is not blank.

    Layers that do not wrap, placed wholly off the canvas: off the left means
    a column past the right of the layer, which once left a negative run:
    mode 2 at 4 or 8 bpp looped forever, mode 3 at 16 bpp copied 128 KB, and
    the others cleared as many pixels as the layer was off the left, so
    -30000 ran far past the line. Off the right at an odd column once wrote
    two pixels past the line at 4 bpp. The trimmed map is 28 wide, so -29 is
    off the left only when the trim is counted. A layer whose window ends
    above its band leaves the band's lines below its bottom.

    Sizes that do not fit: a height of 0 or a width that overflows to 0 once
    divided in the wrap, which faulted on x86 and hung the Pico. A width over
    32767 pixels went negative and ran off the line, even for a mode 2 tile
    set past the end of XRAM. A negative count of rows once wrapped the fit
    check of mode 1 to 64 bytes and read megabytes past XRAM. A width that
    fits an int16_t only undoubled draws nothing doubled."""
    data, tiles, nofont = 0x0800, 0x4000, 0xFFFF

    def m1(xw, yw, x, y, w, h):
        return bytearray((xw, yw)) + le16(x, y, w, h, data, 0xFFFF, nofont)

    def m2(xw, yw, x, y, w, h, tile_ptr=tiles):
        return bytearray((xw, yw)) + le16(x, y, w, h, data, 0xFFFF, tile_ptr)

    def m3(xw, yw, x, y, w, h):
        return bytearray((xw, yw)) + le16(x, y, w, h, data, 0xFFFF)

    band = 12
    layers = [
        lambda y: (3, 0, m3(0, 0, -30000, y, 32, 16)),
        lambda y: (3, 4, m3(0, 0, -33, y, 32, 16)),
        lambda y: (3, 2, m3(0, 0, 321, y, 32, 16)),
        lambda y: (1, 0, m1(0, 0, -30000, y, 4, 2)),
        lambda y: (2, 0x002, m2(0, 0, -40, y, 4, 2)),
        lambda y: (2, 0x003, m2(0, 0, -40, y, 4, 2)),
        lambda y: (2, 0x012, m2(0, 0, -29, y, 4, 2)),
        lambda y: (3, 0, m3(0, 0, 10, y - 40, 32, 16)),
        lambda y: (3, 3, m3(0, 0, 10, y, 64, band)),  # draws
        lambda y: (1, 0, m1(0, 1, 0, 0, 4, 0)),
        lambda y: (1, 0, m1(1, 0, 0, 0, 8192, 1)),
        lambda y: (1, 0, m1(0, 0, 0, 0, 4096, 2)),
        lambda y: (1, 4, m1(0, 0, 0, 0, 21848, -32764)),
        lambda y: (2, 0x000, m2(0, 1, 0, 0, 4, 0)),
        lambda y: (2, 0x000, m2(1, 0, 0, 0, 8192, 1)),
        lambda y: (2, 0x000, m2(0, 0, 0, 0, 5000, 1, tile_ptr=0xFFF0)),
        lambda y: (3, 3, m3(0, 1, 0, 0, 32, 0)),
        lambda y: (3, MODE3_HDBL | 0, m3(1, 0, 0, 0, 20000, 1)),
    ]
    progs, chunks = [], []
    for i, layer in enumerate(layers):
        mode, attr, cfg = layer(i * band)
        at = 0x0100 + i * 0x20
        progs.append((mode, attr, at, 0, i * band, (i + 1) * band))
        chunks.append((at, cfg))
    chunks += [(data, bytes((i * 13 + 7) & 0xFF for i in range(0x3800))),
               (tiles, bytes((i * 7 + 3) & 0xFF for i in range(0x1000))),
               (0xFFF0, bytes((i * 5 + 1) & 0xFF for i in range(0x10)))]
    rom(name, 1, progs, chunks)


nothing_draws("modes_nothing_draws")

# Two 16bpp bitmaps on one line whose data pointers differ in byte parity. A
# 16bpp bitmap at an odd byte is the only fill whose words start part way into
# a pixel, so this is the only way one plane can leave a bit phase behind for
# the next plane to inherit.
cfg_odd = bytearray((0, 1)) + le16(0, 0, 640, 16, 0x0801, 0xFFFF)
cfg_even = bytearray((0, 1)) + le16(0, 0, 640, 16, 0x8000, 0xFFFF)
rom("mode3_16parity", 3,
    [(3, 4, 0x0100, 0, 0, 0), (3, 4, 0x0180, 1, 0, 0)],
    [(0x0100, cfg_odd), (0x0180, cfg_even),
     (0x0801, bytes((i * 13 + 7) & 0xFF for i in range(640 * 16 * 2))),
     (0x8000, bytes((i * 11 + 3) & 0xFF for i in range(640 * 16 * 2)))])

# Three full-width 16bpp bitmaps on one line, the most expensive fill a 640
# wide canvas can be asked for: every pixel is its own halfword, so a pair of
# them is a whole word and the line leans on XRAM as hard as it can.
cfg16 = [bytearray((0, 1)) + le16(0, 0, 640, 8, base, 0xFFFF)
         for base in (0x1000, 0x4000, 0x7000)]
rom("fill_three640_16bpp", 3,
    [(3, 4, 0x0100, 0, 0, 0), (3, 4, 0x0140, 1, 0, 0),
     (3, 4, 0x0180, 2, 0, 0)],
    [(0x0100, cfg16[0]), (0x0140, cfg16[1]), (0x0180, cfg16[2]),
     (0x1000, bytes((i * 13 + 7) & 0xFF for i in range(640 * 8 * 2))),
     (0x4000, bytes((i * 11 + 3) & 0xFF for i in range(640 * 8 * 2))),
     (0x7000, bytes((i * 7 + 1) & 0xFF for i in range(640 * 8 * 2)))])

# The same three 16bpp planes with a stack of sprites over them. Fill and
# sprites are separate engines, but they read through the same XRAM port, and
# a 16bpp fill is the one that wants a word every clock, so this is where the
# port itself is the limit rather than either engine.
spr = bytearray()
for i in range(16):
    spr += le16(i * 38, 100, 0xA000 + (i % 4) * 576) + bytes((4, 0))
spr_img = []
for im in range(4):
    img = le16(*(((im * 47 + t * 13 + 5) & 0xFFFF) for t in range(16 * 16)))
    meta = bytearray()
    for r in range(16):
        meta += ((1 << 31) | 16 if r & 1
                 else (2 << 16) | 14).to_bytes(4, "little")
    spr_img.append((0xA000 + im * 576, img + meta))
rom("fill_three640_16bpp_spr", 3,
    [(3, 4, 0x0100, 0, 0, 0), (3, 4, 0x0140, 1, 0, 0),
     (3, 4, 0x0180, 2, 0, 0), (4, 0, 0x0200, 16, 2, 0, 0)],
    [(0x0100, cfg16[0]), (0x0140, cfg16[1]), (0x0180, cfg16[2]),
     (0x0200, spr),
     (0x1000, bytes((i * 13 + 7) & 0xFF for i in range(640 * 8 * 2))),
     (0x4000, bytes((i * 11 + 3) & 0xFF for i in range(640 * 8 * 2))),
     (0x7000, bytes((i * 7 + 1) & 0xFF for i in range(640 * 8 * 2)))]
    + spr_img)

# Mode 6, the pointer, over a 4 bpp bitmap the pointer is drawn across. The
# program maps the tablet at $FF10 and asks for a shape in its control
# byte; the test puts the pointer on the canvas. With CONFIG the shape is
# the program's own, the sprite before it in its array; without, the
# system's.
MODE6_TABLET = 0xFF10


def mode6(name, canvas, shape, config=None, chunks=()):
    p = Asm()
    p.xreg(1, 0, 0, canvas)
    p.xreg(1, 0, 1, 3, 2, 0x0100, 0, 0, 0)
    p.xreg(0, 0, 3, MODE6_TABLET)
    p.poke(MODE6_TABLET, shape)
    if config is not None:
        p.xreg(1, 0, 1, 6, config)
    p.stp()
    for addr, data in [(0x0100, bytearray((0, 0)) + le16(0, 0, 160, 120, 0x2000, 0xFFFF)),
                       (0x2000, MODE6_CHECKS)] + list(chunks):
        p.rom.add_binary_data(data, 0x10000 + addr)
    note(name, canvas)
    p.write(OUT / f"{name}.rp6502")


def mode6_rows(rows):
    """4 bits a pixel from rows of hex digits, the left pixel high."""
    return bytes(int(r[i:i + 2], 16) for r in rows for i in range(0, len(r), 2))


# The bitmap: 160x120 of blue and grey squares 8 pixels across, the
# built-in palette's 4 and 8.
MODE6_CHECKS = bytes(0x44 if ((t % 80) // 4 + (t // 80) // 8) % 2 else 0x88
                     for t in range(80 * 120))

# The program's pointers. A 16x16 at 4 bpp in its own palette, 0 clear, 1
# white, 2 red and 3 green: a white frame, clear inside, with a red pixel
# at 3,2, its hot spot, and a green block in its top right corner that
# shows which way up it is. The same doubled, its hot spot 8,8 in the
# middle of the pixels drawn. And an 8x8 at 8 bpp in the built-in palette,
# its top row and left column red, 9, flipped both ways, so they show at
# the bottom and the right, its hot spot 7,7 the bottom right corner drawn.
MODE6_IMG4 = mode6_rows([
    "1111111111111111",
    "1000000000003331",
    "1002000000003331",
    "1000000000003331",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1111111111111111"])
MODE6_IMG8 = bytes(9 if r == 0 or c == 0 else 0 for r in range(8) for c in range(8))
MODE6_PAL4 = le16(0, 0xFFFF, 0x003F, 0x07E0, *([0x0020] * 12))


def mode6_sprites():
    return bytearray(le16(3, 2, 0xE100, 0xE200) + bytes((0x33, 0x02))
                     + le16(8, 8, 0xE100, 0xE200) + bytes((0x33, 0xC2))
                     + le16(7, 7, 0xE180, 0xFFFF) + bytes((0x11, 0x33)))


MODE6_DATA = [(0xE100, MODE6_IMG4), (0xE180, MODE6_IMG8), (0xE200, MODE6_PAL4)]
mode6("mode6_custom", 1, 1, 0xE000, [(0xE000, mode6_sprites())] + MODE6_DATA)
mode6("mode6_custom_dbl", 1, 2, 0xE000, [(0xE000, mode6_sprites())] + MODE6_DATA)
mode6("mode6_custom_flip", 1, 3, 0xE000, [(0xE000, mode6_sprites())] + MODE6_DATA)
# The array ends at the last byte of XRAM: its second sprite, at $FFF6,
# is the last there is room for.
mode6("mode6_custom_end", 1, 2, 0xFFEC,
      [(0xFFEC, mode6_sprites()[:20])] + MODE6_DATA)
# One past it, at $10000, draws nothing.
mode6("mode6_custom_past", 1, 3, 0xFFEC,
      [(0xFFEC, mode6_sprites()[:20])] + MODE6_DATA)
# The system's shapes, at each canvas width's size.
mode6("mode6_system320", 1, 4)
mode6("mode6_system640", 3, 9)

# The table names every ROM written here and no other, so no fixture is
# made that no test reads.
TABLE = {}
for line in ARGS.table.read_text().splitlines():
    if line.strip() and not line.startswith("#"):
        name, *rest = line.split()
        TABLE[name] = " ".join(rest)
made = {n for n, _, _ in MANIFEST}
unread = sorted(made - set(TABLE))
unmade = sorted(set(TABLE) - made)
if unread or unmade:
    raise SystemExit(f"vidmodes: {ARGS.table.name} lacks {unread}, "
                     f"and names no ROM for {unmade}")
if ARGS.emit_manifest:
    build.write_text(ARGS.emit_manifest, "".join(
        f"{n} {w} {h} {TABLE[n]}\n" for n, w, h in sorted(MANIFEST)))
