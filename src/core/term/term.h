/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_TERM_TERM_H_
#define _CORE_TERM_TERM_H_

/* The terminal: a VT420 with most of what xterm adds. Bytes go in
 * with term_write and answers to queries go to com_reply (com.h).
 *
 * One terminal follows one stream, and it can be followed at several sizes
 * at once: the console's 40 and 80 columns, and on the RIA a program's own
 * size. Each size is a grid (term_grid_t) with its own cursor position,
 * margins, tab stops and line sizes. Everything else is the same at every
 * size and is kept once in term_t: the parser, every mode, the pens and the
 * saved pens, the character sets and which screen is showing. So a byte is
 * parsed once, and only what moves the cursor or the rows runs once a grid.
 *
 * The terminal holds no cells and no palette. Each grid changes its
 * screens' rows and cells through the cell store (screen.h). The terminal
 * answers queries through com_reply, rings the bell through bel_term
 * (bel.h), and asks the console's terminal (vterm.h) for the size
 * showing, its smooth scrolls and its colors, the same on every machine. */

#include "core/sys/sst.h"
#include "machine.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* TERM_ALT_SCREEN: the ?47 / ?1047 / ?1049 alternate screen.
 *
 * It doubles the cell memory, and on a platform whose cells live in FPGA
 * block memory that is the difference between a feature and a firmware.
 * On an FPGA that cannot spare the blocks, it can be compiled out and the
 * terminal still builds, which is why this is a switch and not a deletion.
 *
 * Off, the escape sequences still parse and the cursor still saves and
 * restores — only the screen swap is skipped, so a full-screen program
 * draws on the primary and leaves its output behind on exit. That is
 * what a terminal without an alternate screen has always done. A machine
 * that follows another's terminal has to use the same setting. */
#ifndef TERM_ALT_SCREEN
#define TERM_ALT_SCREEN 1
#endif

/* TERM_MEM_ROWS: the rows of memory of each screen, TERM_MAX_HEIGHT and the
 * spare row DECSCLM keeps beyond them, which holds the row a smooth scroll
 * moves out while it moves. Every machine keeps it, so every machine runs
 * the same ring, and a row of memory is the same row on each. */
#define TERM_MEM_ROWS (TERM_MAX_HEIGHT + 1)

/* TERM_CELL_TEXT: the cells are text cells (cell_text.h), the text of each
 * cell and whether it shows, for a machine that keeps the console's text
 * but draws nothing. 0 is mode 0's cells (cell_mode0.h), as mode 0 draws
 * them. */
#ifndef TERM_CELL_TEXT
#define TERM_CELL_TEXT 0
#endif

/* TERM_JOB_ROWS: the rows of a pending job (screen.h) the machine's main
 * loop does a pass (draw_task), for a machine whose core must never be
 * away long. A job is then left pending when it starts, and anything that
 * comes for the terminal finishes it first. 0, the default, runs a job to
 * the end at once, inside the operation that starts it. */
#ifndef TERM_JOB_ROWS
#define TERM_JOB_ROWS 0
#endif

/* TERM_MARKS: the store keeps the marks of the console's mouse (screen.h)
 * in step. 0 for a machine with no mouse on its console, whose store then
 * has none to keep. */
#ifndef TERM_MARKS
#define TERM_MARKS 1
#endif

/* A smooth scroll moves a row in this many frames: one scanline a frame on
 * the 16-scanline rows, one every second frame on the 8-scanline rows of
 * the 40-column terminal, so both move a line in the same time. */
#define TERM_SMOOTH_FRAMES 16

/* The widest grid there can be. A screen's is 40 or 80; a program can make
 * the terminal wider than its screen. A grid's height is up to its rows. */
#define TERM_MAX_WIDTH 255
#define TERM_TAB_BITMAP_BYTES ((TERM_MAX_WIDTH + 7) / 8)
/* A grid's height until its machine says otherwise: the 40-column
 * terminal's tallest, and the 80-column terminal's on every display but
 * SXGA. */
#define TERM_STD_HEIGHT 30
/* The sizes one terminal can be followed at: the screen's 40 and 80
 * columns, and a program's own size (RIA_ATTR_RLN_WIDTH and HEIGHT). */
#define TERM_SCREEN_GRIDS 2
#define TERM_MAX_GRIDS 3
/* 16 parameters, as Linux's NPAR. More are dropped; the sequence still runs. */
#define TERM_CSI_PARAM_MAX_LEN 16
/* The colors one OSC can ask for. They are answered when the OSC ends, and
 * this many answers are what the machine holds unread. */
#define TERM_OSC_ASK_MAX 6
/* One OSC item, such as "rgba:ffff/ffff/ffff/ffff", the longest color, or
 * the bytes of a DCS string. Longer ones are ignored. */
#define TERM_OSC_SPEC_MAX 24

// What a DCS string is, in osc_stage: one kept in osc_spec, or DECRSPS's
// DECCIR or DECTABSR, taken a byte at a time.
#define TERM_DCS_KEEP 0
#define TERM_DCS_CIR 1
#define TERM_DCS_TABS 2

// The SGR attributes. All but the italics are also the low bits of a cell's
// attributes (mode0.h); italics are a cell's font. SGR 5 (slow) and SGR 6
// (rapid) live at bits 0-1 so they map onto the live blink phase counter
// directly. A cell carries exactly one of the two; the renderer ANDs it
// against the phase so each pulses at its own rate. See draw.c's
// TERM_BLINK_TICK_FRAMES.
#define TERM_ATTR_BLINK_FAST (1u << 0) // SGR 6 rapid (blink phase bit 0)
#define TERM_ATTR_BLINK (1u << 1)      // SGR 5 slow  (blink phase bit 1)
// The underline's style, a TERM_UL_: SGR 4, kitty's SGR 4:n, and SGR 21.
#define TERM_ATTR_UL_SHIFT 2
#define TERM_ATTR_UL_MASK (7u << TERM_ATTR_UL_SHIFT)
#define TERM_ATTR_UL(style) ((unsigned)(style) << TERM_ATTR_UL_SHIFT)
#define TERM_ATTR_STRIKE (1u << 5)   // SGR 9
#define TERM_ATTR_OVERLINE (1u << 6) // SGR 53
#define TERM_ATTR_ITALIC (1u << 7)   // SGR 3 (ASCII-only, 8x16 mode only)
#define TERM_ATTR_ANY_BLINK (TERM_ATTR_BLINK | TERM_ATTR_BLINK_FAST)
#define TERM_ATTR_CELL_MASK (TERM_ATTR_BLINK | TERM_ATTR_BLINK_FAST | \
                             TERM_ATTR_UL_MASK |                      \
                             TERM_ATTR_STRIKE | TERM_ATTR_OVERLINE)

// The underline styles, numbered as kitty's SGR 4:n.
#define TERM_UL_NONE 0
#define TERM_UL_SINGLE 1
#define TERM_UL_DOUBLE 2
#define TERM_UL_CURLY 3
#define TERM_UL_DOTTED 4
#define TERM_UL_DASHED 5

// A line's size, DEC's line attributes (ESC # 3 to 6). A double-size line
// holds half the columns, each drawn twice as wide; the double-height halves
// draw the top or the bottom half of each glyph, twice as tall.
#define TERM_LINE_NORMAL 0 // ESC # 5
#define TERM_LINE_WIDE 1   // ESC # 6
#define TERM_LINE_TOP 2    // ESC # 3
#define TERM_LINE_BOTTOM 3 // ESC # 4

// A line that wrapped on its own: a glyph went on to the next row from its
// last column, as xterm's LINEWRAPPED. A line attribute beside the size.
#define TERM_LINE_WRAPPED 4

typedef enum
{
    ansi_state_ground,
    ansi_state_esc,         // after ESC
    ansi_state_esc_int,     // after ESC and an intermediate byte, 0x20-0x2F
    ansi_state_csi,         // after CSI, collecting parameters and intermediates
    ansi_state_csi_ignore,  // a malformed CSI, dropped through its final byte
    ansi_state_osc,         // an OSC string, up to BEL or ST
    ansi_state_string,      // SOS, PM or APC, ignored up to ST
    ansi_state_vt52_esc,    // after ESC in VT52 mode
    ansi_state_vt52_row,    // after ESC Y
    ansi_state_vt52_col,    // after ESC Y and the row
    ansi_state_dcs,         // a DCS string, kept for DECRQSS, up to ST
    ansi_state_count
} ansi_state_t;

// DECSCS, CSI Ps1 ; Ps2 * r, as SyncTERM has it: Ps2 picks the speed the
// console's bytes reach the screen at, 0 for unlimited and 1 to this for
// 300 to 115200 baud (term_speed).
#define TERM_SPEED_MAX 11

// The mouse's events a program asks to be told of, as xterm's
// send_mouse_pos: one at a time, set by its DEC private mode. The console's
// mouse sends the reports (core/term/vterm_mouse.h).
#define TERM_MOUSE_OFF 0
#define TERM_MOUSE_X10 1    // ?9: a press
#define TERM_MOUSE_NORMAL 2 // ?1000: a press and a release, and the wheel
#define TERM_MOUSE_HILITE 3 // ?1001: highlight tracking
#define TERM_MOUSE_BUTTON 4 // ?1002: those, and motion with a button held
#define TERM_MOUSE_ANY 5    // ?1003: those, and every motion
#define TERM_MOUSE_LOCATOR 6 // DECELR 1 or 2: the DEC locator (term_locator_t)

// The form of a mouse report, as xterm's extend_coords: one at a time, set
// by its DEC private mode, the X10 form while none is.
#define TERM_MOUSE_FORM_X10 0    // a byte each, from 32
#define TERM_MOUSE_FORM_UTF8 1   // ?1005: a byte or two of UTF-8 each
#define TERM_MOUSE_FORM_SGR 2    // ?1006: numbers, and the release its own
#define TERM_MOUSE_FORM_URXVT 3  // ?1015: numbers
#define TERM_MOUSE_FORM_PIXELS 4 // ?1016: SGR's, in pixels

// The DEC locator's settings, as xterm keeps them: what DECELR, DECSLE and
// DECEFR set. The console's mouse sends its reports (DECLRP) while
// mouse_event is TERM_MOUSE_LOCATOR, and it is the one that fires a
// one-shot locator and the filter rectangle.
#define TERM_LOCATOR_DOWN 1 // DECSLE 1: a button going down is told
#define TERM_LOCATOR_UP 2   // DECSLE 3: a button coming up is told
typedef struct
{
    bool once;      // DECELR 2: the first report turns the locator off
    bool pixels;    // DECELR's Pu 1: positions in pixels, not cells
    uint8_t events; // TERM_LOCATOR_DOWN and _UP
    bool filter;    // the filter rectangle is armed: leaving it is told
    // The filter rectangle DECEFR asked for, from 1, in the locator's
    // units; 0 for an edge it left out, which is where the locator is.
    uint16_t top, left, bottom, right;
} term_locator_t;

// The character sets that G0 to G3 can hold.
#define TERM_CS_ASCII 0 // ESC ( B, and the null and user maps ESC ( U / K
#define TERM_CS_DEC 1   // ESC ( 0, DEC Special Graphics
#define TERM_CS_UK 2    // ESC ( A, ASCII with the pound sign at 0x23
#define TERM_CS_TECH 3  // ESC ( >, DEC Technical
#define TERM_CS_COUNT 4

// Where a pen's color comes from. A palette color keeps its index, so the
// cells take a changed palette entry, and the default colors are their own
// kind, apart from palette 7 and 0, so SGR 39/49 are not SGR 37/40 and OSC 4
// never changes the defaults.
#define TERM_COLOR_DEFAULT 0
#define TERM_COLOR_INDEX 1
#define TERM_COLOR_RGB 2

typedef struct
{
    uint8_t kind;    // TERM_COLOR_
    uint8_t index;   // the palette entry, for TERM_COLOR_INDEX
    uint16_t rgb;    // the color as a pixel, for TERM_COLOR_RGB
    uint8_t r, g, b; // the color as SGR gave it, which DECRQSS gives back
} term_color_t;

// The pen: SGR, origin mode and the character sets, what DECSC saves along
// with the cursor's position.
typedef struct
{
    uint8_t sgr_attr; // TERM_ATTR_ bits
    term_color_t fg, bg;
    term_color_t ul; // SGR 58, when ul_set
    bool ul_set;     // SGR 58 active; SGR 59 and SGR 0 clear it
    bool bold;
    bool faint;
    bool reverse; // SGR 7: the cells swap fg and bg
    bool conceal; // SGR 8: the cells draw fg as bg
    bool protect; // DECSCA 1 or SPA: the cells it writes are protected
    bool origin_mode;
    uint8_t g[4]; // the sets G0 to G3 hold, TERM_CS_
    uint8_t gl;   // the one of them in GL, which the bytes 0x20 to 0x7E draw from
    uint8_t ss;   // 2 or 3: SS2 or SS3 draws the next of them from G2 or G3
} term_pen_t;

// Which erases leave the protected cells alone: none, as after a reset;
// DECSED and DECSEL alone, after a DECSCA (DEC's selective erase); or those
// and ED, EL and ECH too, after an SPA (ECMA-48's guarded areas), unless ERM
// says erase them all. As xterm, one protected bit serves both, and the
// last of DECSCA and SPA picks which.
#define TERM_PROTECT_OFF 0
#define TERM_PROTECT_DEC 1
#define TERM_PROTECT_ISO 2

// One size the terminal is followed at (grid.h).
typedef struct term_grid term_grid_t;

typedef struct
{
    term_pen_t pen[2];   // the pen on each screen
    term_pen_t saved[2]; // DECSC, CSI s, ?1048 and ?1049, on each screen
    bool has_saved[2];   // a DECSC since the last reset, for DECRQM ?1048
    term_pen_t *cur;     // the showing screen's pen
    bool alt_active;     // the alternate screen is showing; term_show sets it
    bool autowrap;        // DECAWM, ?7
    bool insert_mode;     // IRM, CSI 4 h
    bool newline_mode;    // LNM, CSI 20 h: LF, VT and FF also return the carriage
    bool disp_ctrl;       // CRM, CSI 3 h: draw the C0 controls
    bool vt52;            // DECANM reset, ?2 l
    bool app_cursor;      // DECCKM, ?1: the cursor keys send SS3
    bool app_keypad;      // DECKPAM, ESC = or ?66: the keypad sends SS3
    bool backarrow_bs;    // DECBKM, ?67: Backspace sends BS, not DEL
    bool allow_deccolm;   // xterm's ?40: DECCOLM erases and homes, as a width change would
    bool autorepeat;      // DECARM, ?8
    bool ice_colors;      // SyncTERM's ?33: SGR 5/6 also brighten the background
    bool blink_off;       // SyncTERM's ?35: no cell blinks
    bool bracketed_paste; // ?2004: a paste comes between ESC [ 200 ~ and ESC [ 201 ~
    uint8_t mouse_event;  // TERM_MOUSE_: the mouse's events a program is told of
    uint8_t mouse_form;   // TERM_MOUSE_FORM_: the form they are told in
    bool focus_events;    // ?1004: the window gaining and losing focus is told
    bool alt_scroll;      // ?1007: on the alternate screen the wheel sends the cursor keys
    term_locator_t locator; // the DEC locator's settings
    uint8_t modify_other_keys; // xterm's modifyOtherKeys, 0 to 3: CSI > 4 ; n m
    bool format_other_keys;    // xterm's formatOtherKeys: CSI > 4 ; 1 f
    bool lr_margins;      // DECLRMM, ?69: CSI s sets the left and right margins
    bool rect_attrs;      // DECSACE 2: DECCARA and DECRARA change a rectangle, not a stream
    uint8_t level;        // DECSCL's conformance level, 61 (VT100) to 64 (VT420)
    uint8_t protect_mode; // TERM_PROTECT_
    bool erase_all;       // ERM, CSI 6 h: ED, EL and ECH erase the protected cells too
    bool reverse_screen;  // DECSCNM, ?5: every cell's colors swapped
    bool smooth_scroll;   // DECSCLM, ?4: a line feed or a reverse index moves the rows a scanline a frame
    bool smooth_released; // term_release_smooth: nothing waits for a smooth scroll until DECSCLM is set again
    bool cursor_enabled;  // DECTCEM, ?25
    uint8_t cursor_style; // DECSCUSR Ps: 0/1/2 block, 3/4 underline, 5/6 bar
    uint8_t speed;        // DECSCS's Ps2, 0 (unlimited) to TERM_SPEED_MAX: term_speed
    uint8_t last_glyph;   // for REP
    uint8_t last_ss;      // and the single shift it was drawn with, 0, 2 or 3
    bool rep_valid;       // the last thing written was a glyph
    uint16_t ris_count;   // the RISes, counted: each erases what was laid out on the screens before it
    /* The parser. */
    uint8_t ansi_state; // an ansi_state_t
    uint16_t csi_param[TERM_CSI_PARAM_MAX_LEN];
    char csi_separator[TERM_CSI_PARAM_MAX_LEN]; // the byte after each parameter: ';', ':' or 0
    uint8_t csi_param_count;  // the parameter being collected; at dispatch, how many there are
    uint8_t csi_private;      // '<', '=', '>', '?' as the first byte, or 0
    uint8_t csi_intermediate; // the one intermediate of a CSI or ESC sequence, 0, or 0xFF for more
    bool csi_colon;           // a ':' was seen, which only SGR takes
    bool csi_any;             // a parameter byte was seen, so a private marker is too late
    bool osc_pending;         // an ESC arrived inside an OSC, so ESC \ ends it
    bool dcs_pending;         // the same inside a DCS, whose bytes are in osc_spec
    uint16_t osc_ps;          // the OSC command number
    uint8_t osc_stage;        // 0 collecting the number, 1 the items, 2 dropping the string
    uint8_t osc_item;         // how many items of the command are done
    uint16_t osc_index;       // OSC 4: the palette entry the next color is for
    uint8_t osc_len;          // bytes in osc_spec, or more than TERM_OSC_SPEC_MAX when too long
    char osc_spec[TERM_OSC_SPEC_MAX];
    uint8_t osc_asks;         // the colors this OSC has asked for so far
    struct
    {
        uint16_t which; // a palette entry, or VTERM_COLOR_
        uint16_t color; // what it was when it was asked for
    } osc_ask[TERM_OSC_ASK_MAX];
    /* The sizes it is followed at. */
    term_grid_t *grids[TERM_MAX_GRIDS];
    uint8_t grid_count;
} term_t;

// A new terminal followed at the given grids, after a RIS.
void term_init(term_t *t, term_grid_t *const *grids, uint8_t count);

// One byte of the stream. No job (screen.h) is pending on any screen of
// its grids: whoever feeds the terminal finishes them first.
void term_write(term_t *t, uint8_t ch);

// Whether a screen of the terminal's grids has a job pending, which only a
// machine with TERM_JOB_ROWS leaves.
bool term_job_pending(const term_t *t);

// The next rows, up to rows of them in all, of the jobs the screens of the
// terminal's grids have pending, in the order of the grids.
void term_job_step(term_t *t, unsigned rows);

// Every job the screens of the terminal's grids have pending runs to the
// end.
void term_job_finish(term_t *t);

// True when ch must wait for a smooth scroll still moving: it would scroll
// that region again, or set the margins (DECSTBM), as on a VT100. The
// byte is not taken; whoever feeds the terminal holds it and the bytes
// after it, and writes it once this is false. Other bytes go on into the
// rows while they move.
bool term_holds(const term_t *t, uint8_t ch);

// The end of a chain: from here nothing waits for a smooth scroll, so what
// was held goes out at once, and a scroll that reaches one still moving
// snaps it into place. It lasts until DECSCLM is set or reset again, which
// the soft reset at the end of a chain does.
void term_release_smooth(term_t *t);

// The speed DECSCS set, in bits a second, 0 for unlimited: one byte every
// 10 bits at it reaches the terminal. The machine that feeds the terminal
// paces the console's bytes to it; the terminal only keeps it.
uint32_t term_speed(const term_t *t);

// RIS, and the system's soft reset: RIS leaving the screen and the cursor.
void term_RIS(term_t *t);
void term_RIS_no_clear(term_t *t);

// Follow the terminal at one more grid, after the screen's: a copy of from,
// its cursors, margins, tab stops and line sizes, with its own line sizes in
// lines, rows for each screen. Dropping it leaves the others as they are.
void term_add_grid(term_t *t, term_grid_t *g, const term_grid_t *from,
                   uint8_t *lines, uint8_t rows);
void term_drop_grid(term_t *t, term_grid_t *g);

// The pen of the screen showing.
static inline term_pen_t *term_pen(const term_t *t)
{
    return t->cur;
}

// Whether the cells the pen writes are protected.
static inline bool term_protecting(const term_t *t)
{
    return t->cur->protect;
}

// Whether an erase leaves the protected cells alone: DECSED and DECSEL
// (dec), or ED, EL and ECH.
static inline bool term_erase_selective(const term_t *t, bool dec)
{
    if (dec)
        return t->protect_mode != TERM_PROTECT_OFF;
    return t->protect_mode == TERM_PROTECT_ISO && !t->erase_all;
}

/* ---- savestate ----------------------------------------------------------
 *
 * The rows of a terminal for its owner's SST_TABLE (sst.h), field by
 * field, so no padding reaches the blob. The owner carries alt_active,
 * whose load is term_show, and the sizes a terminal is followed at, which
 * are its own. A grid's rows are in grid.h. */

#define TERM_PEN_SST_ROWS(Y, p)                                        \
    Y(U8, p.sgr_attr)                                                  \
    Y(U8, p.fg.kind) Y(U8, p.fg.index) Y(U16, p.fg.rgb)                \
    Y(U8, p.fg.r) Y(U8, p.fg.g) Y(U8, p.fg.b)                          \
    Y(U8, p.bg.kind) Y(U8, p.bg.index) Y(U16, p.bg.rgb)                \
    Y(U8, p.bg.r) Y(U8, p.bg.g) Y(U8, p.bg.b)                          \
    Y(U8, p.ul.kind) Y(U8, p.ul.index) Y(U16, p.ul.rgb)                \
    Y(U8, p.ul.r) Y(U8, p.ul.g) Y(U8, p.ul.b)                          \
    Y(BOOL, p.ul_set) Y(BOOL, p.bold) Y(BOOL, p.faint)                 \
    Y(BOOL, p.reverse) Y(BOOL, p.conceal) Y(BOOL, p.protect)           \
    Y(BOOL, p.origin_mode)                                             \
    Y(U8, p.g[0]) Y(U8, p.g[1]) Y(U8, p.g[2]) Y(U8, p.g[3])            \
    Y(U8, p.gl) Y(U8, p.ss)

#define TERM_OSC_ASK_SST_ROWS(Y, a) Y(U16, a.which) Y(U16, a.color)

#define TERM_SST_ROWS(X, t)                                            \
    X(STRUCT, t.pen[0], TERM_PEN_SST_ROWS)                             \
    X(STRUCT, t.saved[0], TERM_PEN_SST_ROWS)                           \
    X(BOOL, t.has_saved[0])                                            \
    X(STRUCT, t.pen[1], TERM_PEN_SST_ROWS)                             \
    X(STRUCT, t.saved[1], TERM_PEN_SST_ROWS)                           \
    X(BOOL, t.has_saved[1])                                            \
    X(BOOL, t.autowrap)                                                \
    X(BOOL, t.insert_mode)                                             \
    X(BOOL, t.newline_mode)                                            \
    X(BOOL, t.disp_ctrl)                                               \
    X(BOOL, t.vt52)                                                    \
    X(BOOL, t.app_cursor)                                              \
    X(BOOL, t.app_keypad)                                              \
    X(BOOL, t.backarrow_bs)                                            \
    X(BOOL, t.allow_deccolm)                                           \
    X(BOOL, t.autorepeat)                                              \
    X(BOOL, t.ice_colors)                                              \
    X(BOOL, t.blink_off)                                               \
    X(BOOL, t.bracketed_paste)                                         \
    X(U8, t.mouse_event)                                               \
    X(U8, t.mouse_form)                                                \
    X(BOOL, t.focus_events)                                            \
    X(BOOL, t.alt_scroll)                                              \
    X(BOOL, t.locator.once)                                            \
    X(BOOL, t.locator.pixels)                                          \
    X(U8, t.locator.events)                                            \
    X(BOOL, t.locator.filter)                                          \
    X(U16, t.locator.top)                                              \
    X(U16, t.locator.left)                                             \
    X(U16, t.locator.bottom)                                           \
    X(U16, t.locator.right)                                            \
    X(U8, t.modify_other_keys)                                         \
    X(BOOL, t.format_other_keys)                                       \
    X(BOOL, t.lr_margins)                                              \
    X(BOOL, t.rect_attrs)                                              \
    X(U8, t.level)                                                     \
    X(U8, t.protect_mode)                                              \
    X(BOOL, t.erase_all)                                               \
    X(BOOL, t.reverse_screen)                                          \
    X(BOOL, t.smooth_scroll)                                           \
    X(BOOL, t.smooth_released)                                         \
    X(BOOL, t.cursor_enabled)                                          \
    X(U8, t.cursor_style)                                              \
    X(U8, t.speed)                                                     \
    X(U8, t.last_glyph)                                                \
    X(U8, t.last_ss)                                                   \
    X(BOOL, t.rep_valid)                                               \
    X(U16, t.ris_count)                                                \
    X(U8, t.ansi_state)                                                \
    X(U16S, t.csi_param)                                               \
    X(BYTES, t.csi_separator)                                          \
    X(U8, t.csi_param_count)                                           \
    X(U8, t.csi_private)                                               \
    X(U8, t.csi_intermediate)                                          \
    X(BOOL, t.csi_colon)                                               \
    X(BOOL, t.csi_any)                                                 \
    X(BOOL, t.osc_pending)                                             \
    X(BOOL, t.dcs_pending)                                             \
    X(U16, t.osc_ps)                                                   \
    X(U8, t.osc_stage)                                                 \
    X(U8, t.osc_item)                                                  \
    X(U16, t.osc_index)                                                \
    X(U8, t.osc_len)                                                   \
    X(BYTES, t.osc_spec)                                               \
    X(U8, t.osc_asks)                                                  \
    X(STRUCTS, t.osc_ask, TERM_OSC_ASK_SST_ROWS)

/* Whether what TERM_SST_ROWS loaded is in range: the parser's state and
 * modes, and the counts that index its arrays. False, after sst_refuse,
 * when not. */
bool term_sst_ok(sst_cursor_t *c, const term_t *t);

/* Shows the primary screen or the alternate: the pen, the cursors and the
 * line sizes follow. A savestate load calls it with the alt_active it
 * carries. */
void term_show(term_t *t, bool alt);

#endif /* _CORE_TERM_TERM_H_ */
