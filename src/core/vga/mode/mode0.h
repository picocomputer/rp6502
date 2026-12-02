/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_VGA_MODE0_H_
#define _CORE_VGA_MODE0_H_

/* Mode 0 draws the console's terminal. Everything it draws from is here:
 * the cells and a few words that say which cells make each row, where the
 * cursor is and how the screen looks. The cell store (core/term/screen.c)
 * writes the cells, draw.c the words and the palette, and the renderer
 * reads them: mode0.c on a machine that draws in software, mode0.sv on one
 * that draws in fabric, where the linker places them on its memories. */

#include "core/sys/sst.h"
#include "core/term/color.h"
#include "core/term/term.h"
#include "core/vga/mode/mode.h"
#include "core/vga/pixel_format.h"
#include "core/vga/prog.h"
#include "core/vga/vga.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* A cell is in two tables, indexed alike. mode0_cells has its glyph and
 * its attributes in one word, which is all a scanline reads. mode0_colors
 * has its three colors, which are read when a row's pixel pairs are built.
 * The cell store takes both from the pen as the cell is written.
 *
 * The glyph is its place in a row of the font (core/term/font.h), so a
 * scanline draws any cell with one lookup. A character of the code page is
 * its code. Italics and DEC Special Graphics are in the font's second
 * table, at MODE0_GLYPH_OTHER and on, and the size of the glyphs is in
 * that, so the 40- and 80-column cells of one character differ.
 *
 * The attributes are the TERM_ATTR_ bits of TERM_ATTR_CELL_MASK, which the
 * renderer draws, and above them:
 *
 * MODE0_ATTR_UL_COLOR: the underline has a color of its own, SGR 58's.
 * Without it the underline is the foreground's, and a scanline draws it
 * with the glyph and reads no color.
 *
 * MODE0_ATTR_GUARD: DECSCA or SPA guards the cell from the selective
 * erases.
 *
 * MODE0_ATTR_BOLD: the cell is bold. Its ink is drawn in the bright entry
 * of its palette color, 8 above it, and the default foreground in entry 15;
 * an RGB ink, or any other entry, is drawn as it is.
 *
 * MODE0_ATTR_CONCEAL: the ink is drawn in the background's color.
 *
 * MODE0_ATTR_REVERSE: the colors are drawn swapped, so the ink is the
 * background.
 *
 * MODE0_ATTR_WRITTEN: the cell was written, as xterm's CHARDRAWN has it,
 * not only erased (core/term/cell.h).
 *
 * The guard is for the selective erases and the written bit for a copy of
 * the text; no renderer draws them. A cell's colors are the pen's, and its
 * bold, conceal and reverse are drawn from its attributes
 * (mode0_cell_shows) when a row's colors are looked up, so the sequences
 * that change the attributes of cells already written (DECCARA and
 * DECRARA) change bits alone.
 *
 * Only the underlines, the strike and the overline change what a scanline
 * draws, and only on their own rows of the glyph. On every other row a
 * scanline reads the glyph alone. */
typedef struct
{
    uint16_t glyph;
    uint16_t attributes;
} mode0_cell_t;
#define MODE0_GLYPH_OTHER(rows) (0x100u * (rows))
#define MODE0_GLYPH_ITALIC(rows, code) ((uint16_t)(MODE0_GLYPH_OTHER(rows) + (code)))
#define MODE0_GLYPH_DEC(rows, code) ((uint16_t)(MODE0_GLYPH_OTHER(rows) + 0x80u + (code)))
#define MODE0_GLYPH_TECH(rows, code) ((uint16_t)(MODE0_GLYPH_OTHER(rows) + 0x5Fu + (code)))
#define MODE0_ATTR_UL_COLOR (1u << 8)
#define MODE0_ATTR_GUARD (1u << 9)
#define MODE0_ATTR_BOLD (1u << 10)
#define MODE0_ATTR_CONCEAL (1u << 11)
#define MODE0_ATTR_REVERSE (1u << 12)
#define MODE0_ATTR_WRITTEN (1u << 13)
/* The attributes that put a line through a cell. */
#define MODE0_ATTR_LINES (TERM_ATTR_UL_MASK | TERM_ATTR_STRIKE | TERM_ATTR_OVERLINE)

/* Whether a glyph is in a font of this many rows: the code page's 256, the
 * italics of ASCII, DEC Technical's 0x21 to 0x7E, or DEC Special Graphics's
 * 0x5F to 0x7E. */
static inline bool mode0_glyph_ok(uint16_t glyph, unsigned rows)
{
    return glyph < 0x100 || (uint16_t)(glyph - MODE0_GLYPH_OTHER(rows)) < 0x80 ||
           (uint16_t)(glyph - MODE0_GLYPH_TECH(rows, 0x21)) < 0x5E ||
           (uint16_t)(glyph - MODE0_GLYPH_DEC(rows, 0x5F)) < 0x20;
}

/* Whether a glyph is DEC Special Graphics's, or DEC Technical's. */
static inline bool mode0_glyph_is_dec(uint16_t glyph)
{
    return glyph >= 0x100 && (glyph & 0xFF) >= 0xDF;
}

static inline bool mode0_glyph_is_tech(uint16_t glyph)
{
    return glyph >= 0x100 && (glyph & 0xFF) >= 0x80 && (glyph & 0xFF) < 0xDF;
}

/* The character a glyph is. */
static inline uint8_t mode0_glyph_code(uint16_t glyph)
{
    if (glyph < 0x100)
        return (uint8_t)glyph;
    return mode0_glyph_is_tech(glyph) ? (uint8_t)((glyph & 0xFF) - 0x5F) : (uint8_t)(glyph & 0x7F);
}

/* The underlines: the pixels of each TERM_UL_ style, leftmost in bit 7, on
 * the last three rows of a glyph, which are [1] to [3]. Row [0] is every
 * other row of the glyph and holds nothing. One for the 16 rows of the
 * 80-column glyphs and one for the 8 rows of the 40-column ones. A style's
 * pixels are the same in every cell, so a run of cells joins up. */
extern const uint8_t mode0_underline16[4][8];
extern const uint8_t mode0_underline8[4][8];

/* The underline color is SGR 58's, or the foreground's if none is set.
 *
 * A color is one of two things, told apart by the pixel format's opaque
 * bit. Set, it is a pixel, drawn as it is: an RGB color. Clear, it is an
 * entry of the palette, in bits 15:6, so a cell drawn in a palette color
 * or a default color takes a change to that color with no one touching the
 * cell. Whether such a color is transparent is the entry's to say. */
typedef struct
{
    uint16_t fg_color;
    uint16_t bg_color;
    uint16_t ul_color;
} mode0_colors_t;

/* The colors a cell can name, in bits 15:6 of a color whose opaque bit is
 * clear: 8 bits of an entry of the console's palette (vterm_palette), then
 * a bit for faint, SGR 2, so bits 8:0 are the address of a palette of 512,
 * the console's 256 then their faint twins. A bit above them says the color
 * is a default instead, the foreground or the background by bit 0, which
 * are two of the console's special colors (vterm_specials), or with the
 * faint bit their faint twins. A faint color is mode0_faint of its own.
 * MODE0_ENTRY names a color by the console's number for it, 0 to 255 for
 * the palette and MODE0_DEFAULT_FG or _BG for the defaults.
 *
 * The software renderer keeps the faint twins in tables (mode0_faint_palette
 * and mode0_faint_defaults), which draw.c makes from the console's. A fabric
 * halves the channels in wiring as it draws, and reads the palette from its
 * own memory (mode0_palette), which draw.c copies the console's palette to,
 * two entries a word, entry 0 in the low half. */
#define MODE0_DEFAULT_FG 256
#define MODE0_DEFAULT_BG 257
#define MODE0_DEFAULTS 2
#define MODE0_ENTRY_SHIFT 6
#define MODE0_CODE_FAINT 0x100u
#define MODE0_CODE_DEFAULT 0x200u
#define MODE0_ENTRY(entry, faint)                                                       \
    ((uint16_t)((((unsigned)(entry) < VTERM_PALETTE                                     \
                      ? (unsigned)(entry)                                               \
                      : MODE0_CODE_DEFAULT | ((unsigned)(entry) - VTERM_PALETTE)) |    \
                 ((faint) ? MODE0_CODE_FAINT : 0u))                                     \
                << MODE0_ENTRY_SHIFT))
/* Word i of a fabric's copy of the palette. */
static inline uint32_t mode0_palette_word(const uint16_t *palette, unsigned i)
{
    return palette[2 * i] | (uint32_t)palette[2 * i + 1] << 16;
}
#ifdef RP6502_VGA_FABRIC
extern volatile uint32_t mode0_palette[VTERM_PALETTE / 2];
#else
extern uint16_t mode0_faint_palette[VTERM_PALETTE];
extern uint16_t mode0_faint_defaults[MODE0_DEFAULTS];
#endif

_Static_assert(MODE0_DEFAULT_FG == VTERM_COLOR_FG && MODE0_DEFAULT_BG == VTERM_COLOR_BG &&
                   VTERM_PALETTE == 256,
               "mode 0's colors are the console's palette of 256 and its default colors");

_Static_assert(MODE0_ENTRY_SHIFT == SCANVIDEO_ALPHA_PIN + 1,
               "a color's code sits above the opaque bit, which is clear for one");

#ifndef RP6502_VGA_FABRIC
/* The pixel of a faint color, of the palette or a default, by its code. */
uint16_t mode0_color_rest(unsigned code);

/* The pixel a cell's color is drawn as. The default colors, which plain
 * text has, and the entries of the console's palette are the commonest, so
 * the renderer takes them in line; the faint ones are rarer. */
static inline uint16_t mode0_color(uint16_t color)
{
    if (color & SCANVIDEO_ALPHA_MASK)
        return color;
    const unsigned code = color >> MODE0_ENTRY_SHIFT;
    if (MODE_LIKELY(code < VTERM_PALETTE))
        return vterm_palette[code];
    if ((code | 1) == (MODE0_CODE_DEFAULT | 1))
        return vterm_specials[code & 1];
    return mode0_color_rest(code);
}
#endif

/* A bold cell's ink: entries 0 to 7 of the palette, faint or not, are drawn
 * 8 above, and the default foreground, faint or not, as entry 15. */
static inline uint16_t mode0_bold(uint16_t ink)
{
    if (ink & SCANVIDEO_ALPHA_MASK)
        return ink;
    const unsigned code = ink >> MODE0_ENTRY_SHIFT;
    if (!(code & MODE0_CODE_DEFAULT) && (code & 0xFF) < 8)
        return (uint16_t)((code + 8) << MODE0_ENTRY_SHIFT);
    if (code == MODE0_CODE_DEFAULT || code == (MODE0_CODE_DEFAULT | MODE0_CODE_FAINT))
        return MODE0_ENTRY(15, code & MODE0_CODE_FAINT);
    return ink;
}

/* The ink and the background a cell shows, as colors of mode0_color: its
 * own, the ink made bright when it is bold, the two swapped when it is
 * reversed, then the ink the background when it is concealed. */
static inline void mode0_cell_shows(const mode0_cell_t *cell, const mode0_colors_t *colors,
                                    uint16_t *fg, uint16_t *bg)
{
    const uint16_t a = cell->attributes;
    uint16_t f = colors->fg_color;
    uint16_t b = colors->bg_color;
    if (a & MODE0_ATTR_BOLD)
        f = mode0_bold(f);
    if (a & MODE0_ATTR_REVERSE)
    {
        const uint16_t t = f;
        f = b;
        b = t;
    }
    if (a & MODE0_ATTR_CONCEAL)
        f = b;
    *fg = f;
    *bg = b;
}

/* Whether two pixels show the same color, opaque or not. */
static inline bool mode0_same(uint16_t a, uint16_t b)
{
    return !((a ^ b) & ~SCANVIDEO_ALPHA_MASK);
}

/* Whether a color names an entry the palette has, as every RGB color does. */
static inline bool mode0_color_ok(uint16_t color)
{
    const unsigned code = color >> MODE0_ENTRY_SHIFT;
    return (color & SCANVIDEO_ALPHA_MASK) || code < MODE0_CODE_DEFAULT ||
           (code & ~(MODE0_CODE_FAINT | 1u)) == MODE0_CODE_DEFAULT;
}

/* A pixel at half brightness, for SGR 2. */
static inline uint16_t mode0_faint(uint16_t c)
{
    uint16_t r = SCANVIDEO_R5_FROM_PIXEL(c) >> 1;
    uint16_t g = SCANVIDEO_G5_FROM_PIXEL(c) >> 1;
    uint16_t b = SCANVIDEO_B5_FROM_PIXEL(c) >> 1;
    return SCANVIDEO_PIXEL_FROM_RGB5(r, g, b) | (c & SCANVIDEO_ALPHA_MASK);
}

_Static_assert(sizeof(mode0_cell_t) == 4, "a cell is a word");
_Static_assert(sizeof(mode0_colors_t) == 6, "a cell's colors are three halfwords");

/* The cells of every screen: the 40-column terminal's primary and
 * alternate, then the 80-column terminal's. */
#define MODE0_SCREENS (TERM_ALT_SCREEN ? 2 : 1)
#define MODE0_CELLS_40 (40 * TERM_MEM_ROWS * MODE0_SCREENS)
#define MODE0_CELLS (MODE0_CELLS_40 + 80 * TERM_MEM_ROWS * MODE0_SCREENS)
extern mode0_cell_t mode0_cells[MODE0_CELLS];
extern mode0_colors_t mode0_colors[MODE0_CELLS];

/* The words, all of them whole 32-bit words, because a fabric's registers
 * take nothing smaller. They describe the terminal showing.
 *
 * row: a row's first cell in mode0_cells, its TERM_LINE_ size, and the
 *   columns [from, to) of the row the selection takes; from equal to to is
 *   none. The columns are the row's own, half the width on a row of double
 *   width.
 * cursor: x; y; the DECSCUSR style; whether its blink has it lit; whether
 *   it is shown at all; and whether the host's window has lost the focus.
 * cursor_color: OSC 12's color.
 * highlight: OSC 17's color, xterm's highlightColor, the selection's
 *   background, in bits 15:0, a pixel, and MODE0_HIGHLIGHT when it
 *   counts: when it is neither the default foreground as DECSCNM shows it
 *   now nor the default foreground at power-up, as xterm's updatedXtermGC
 *   has it (use_selbg, with T_COLOR(TEXT_FG) and dft_foreground).
 * highlight_text: OSC 19's color, xterm's highlightTextColor, the
 *   selection's text, the same way: MODE0_HIGHLIGHT when it is neither the
 *   default background as DECSCNM shows it now nor the default background
 *   at power-up (use_selfg, with T_COLOR(TEXT_BG) and dft_background).
 * defaults: the default foreground in bits 15:0 and the default background
 *   in bits 31:16, the console's (vterm_specials), as pixels. A fabric draws
 *   the default colors from them; the software renderer reads the
 *   console's.
 *
 * A cell shows its colors as xterm's updatedXtermGC draws them, with
 * highlightColorMode and highlightReverse on. Its ink is made bright when
 * it is bold, and the two are swapped by DECSCNM. A selection color is
 * used on a cell when it counts and is neither of the cell's two colors.
 * A cell that the selection takes, or that is reversed, but not both, so
 * a reversed cell outside the selection too, as on xterm, shows:
 *   both colors used: the text color on its paper;
 *   the background color alone: its ink on the background color;
 *   the text color alone: the text color on its ink;
 *   neither: its two colors swapped.
 * A reversed cell in the selection shows:
 *   both used: the background color on the text color;
 *   the background color alone: the background color on its ink;
 *   the text color alone: its ink on the text color;
 *   neither: its two colors as they are.
 * Last, a cell concealed, or blinking in its off phase, shows its paper
 * for its ink.
 *
 * The cursor is drawn as xterm draws it, from the colors its cell shows,
 * but a blank cell with an ink of its own on the default background shows
 * the default ink under it, as xterm's ShowCursor has it. An ink that is
 * the background is first whichever default color is further from it. A
 * block fills the cell and draws the glyph and its lines in the
 * background, but no glyph of a cell concealed or blinking off. Its fill
 * is the cell's ink where the cursor's color is the cell's default ink
 * (the default foreground, or the default background on a cell shown
 * reversed by its own reverse, DECSCNM or the selection, xterm's
 * ReverseOrHilite), the default ink where it is the default paper, and the
 * cursor's color otherwise; then the ink where that is the background, so
 * no block hides its glyph, as xterm's can. An underline on the row's last
 * two scanlines, or a bar of two pixels at the cell's left and four on a
 * row of double width, is drawn over the cell as it shows, in the cursor's
 * color, or the ink where that is the background. With the focus lost, a
 * block is a box instead, as xterm's: a pixel's outline of the cell, over
 * the cell as it shows, in the color an underline takes; and no cursor
 * blinks.
 * screen: the blink phase a cell's TERM_ATTR_ANY_BLINK bits are tested
 *   against, and DECSCNM.
 * smooth: a smooth scroll (DECSCLM) moving, which mode 0 draws over the
 *   row words, which already have the rows in their new places: the rows
 *   top to bot, which way they move, and whether one is moving. Zero when
 *   none is.
 * smooth_frame: the first frame that shows the rows a scanline on their
 *   way.
 * smooth_ghost: the row word of the row moving out, which is in none of
 *   the row words any more.
 * publish: written last, once the others describe one picture. A fabric
 *   that copies the words as a frame starts takes none of them while a
 *   publish is part way through, and then reads this word back 0 until the
 *   next publish is taken whole. Memory reads back the 1 written. */
#define MODE0_ROWS 32
typedef struct
{
    uint32_t row[MODE0_ROWS];
    uint32_t cursor;
    uint32_t cursor_color;
    uint32_t highlight;
    uint32_t highlight_text;
    uint32_t defaults;
    uint32_t screen;
    uint32_t smooth;
    uint32_t smooth_frame;
    uint32_t smooth_ghost;
    uint32_t publish;
} mode0_regs_t;

_Static_assert(TERM_MAX_HEIGHT <= MODE0_ROWS, "a row word for every row");
_Static_assert(MODE0_CELLS <= 0x10000, "a row word holds a 16-bit cell");

extern volatile mode0_regs_t mode0_regs;

#define MODE0_SMOOTH_ON (1u << 17)
#define MODE0_SMOOTH_UP (1u << 16)
#define MODE0_SMOOTH(top, bot, up) \
    ((uint32_t)(top) | ((uint32_t)(bot) << 8) | ((up) ? MODE0_SMOOTH_UP : 0) | MODE0_SMOOTH_ON)
#define MODE0_SMOOTH_TOP(w) ((uint8_t)(w))
#define MODE0_SMOOTH_BOT(w) ((uint8_t)((w) >> 8))

/* How many scanlines a smooth scroll that started showing at frame `start`
 * has moved by frame `now`, on rows `ch` scanlines tall: one a frame on 16,
 * one every second frame on 8, so a row takes TERM_SMOOTH_FRAMES either
 * way, and `ch` once it is over. */
static inline unsigned mode0_smooth_moved(uint32_t start, uint32_t now, unsigned ch)
{
    int32_t frames = (int32_t)(now - start);
    if (frames < 0)
        return 0;
    unsigned moved = (unsigned)frames / (TERM_SMOOTH_FRAMES / ch) + 1;
    return moved < ch ? moved : ch;
}

#define MODE0_ROW(cell, size) ((uint32_t)(cell) | ((uint32_t)(size) << 16))
#define MODE0_ROW_SELECT(from, to) (((uint32_t)(from) << 18) | ((uint32_t)(to) << 25))
#define MODE0_ROW_CELL(w) ((uint16_t)(w))
#define MODE0_ROW_SIZE(w) ((uint8_t)(((w) >> 16) & 3))
#define MODE0_ROW_FROM(w) ((uint8_t)(((w) >> 18) & 0x7F))
#define MODE0_ROW_TO(w) ((uint8_t)((w) >> 25))
_Static_assert(80 <= 0x7F, "a column of the selection in seven bits");

#define MODE0_HIGHLIGHT (1u << 16)

#define MODE0_CURSOR_UNFOCUSED (1u << 26)
#define MODE0_CURSOR_ENABLED (1u << 25)
#define MODE0_CURSOR_LIT (1u << 24)
#define MODE0_CURSOR(x, y, style) \
    ((uint32_t)(x) | ((uint32_t)(y) << 8) | ((uint32_t)(style) << 16))
#define MODE0_CURSOR_X(w) ((uint8_t)(w))
#define MODE0_CURSOR_Y(w) ((uint8_t)((w) >> 8))
#define MODE0_CURSOR_STYLE(w) ((uint8_t)((w) >> 16))

#define MODE0_SCREEN_REVERSE (1u << 2)
#define MODE0_SCREEN_BLINK(w) ((uint8_t)((w) & 3))

bool mode0_prog(uint16_t *xregs);

/* The terminal's place on a canvas w by h, which every machine that programs
 * mode 0 works out the same way. BEGIN and END both 0 give the tallest
 * terminal that fits, centered, so a canvas that is not a whole number of
 * rows tall splits the spare scanlines above and below it: 2..178 at 180 and
 * 4..356 at 360. END 0 alone runs to the bottom of the canvas. False when the
 * scanlines between BEGIN and END are not a whole number of rows. */
static inline bool mode0_layout(int16_t w, int16_t h,
                                int16_t *begin, int16_t *end,
                                uint8_t *cols, uint8_t *rows)
{
    const int16_t px = (int16_t)vga_term_row_px(w);
    if (!*begin && !*end)
    {
        *begin = (int16_t)(h % px / 2);
        *end = (int16_t)(*begin + h / px * px);
    }
    if (!*end)
        *end = h;
    const int16_t count = (int16_t)(*end - *begin);
    if (!count || count % px)
        return false;
    *cols = (uint8_t)vga_term_columns(w);
    *rows = (uint8_t)(count / px);
    return true;
}

/* Whether a mode 0 program of xregs (PLANE, BEGIN and END at 2, 3 and 4)
 * succeeds on a canvas w by h, its scanlines, and the terminal it gives. The
 * VGA programs mode 0 with it, and the RIA works out the VGA's terminal with
 * it as it sends the xreg, without waiting for the ack. */
static inline bool mode0_place(int16_t w, int16_t h, const uint16_t *xregs,
                               int16_t *begin, int16_t *end,
                               uint8_t *cols, uint8_t *rows)
{
    int16_t plane = (int16_t)xregs[2];
    *begin = (int16_t)xregs[3];
    *end = (int16_t)xregs[4];
    if (!mode0_layout(w, h, begin, end, cols, rows))
        return false;
    return plane >= 0 && plane < SCANVIDEO_PLANE_COUNT &&
           *begin >= 0 && *end <= h && *end - *begin >= 1;
}

/* The savestate carries the cells and their colors, written as they lie in
 * memory, in this build's byte order. The palette is the console's
 * terminal's, which DRAW_DRIVER saves, and draw.c makes the faint half
 * from it again. The words are not carried: the canvas's load publishes the
 * console again.
 *
 * MODE0_DRIVER follows DRAW_DRIVER in the driver list, because the cells'
 * save first finishes the screens' jobs, which changes cells. */
extern const sst_table_t mode0_sst;

#define MODE0_DRIVER DRIVER(                                   \
    SST("MOD0", mode0))

/* The renderer, for options of 0, which is all mode 0 has. A fabric build
 * has no renderers. */
#ifndef RP6502_VGA_FABRIC
vga_fill_fn_t mode0_fill_fn(uint16_t options);
#endif

#endif /* _CORE_VGA_MODE0_H_ */
