/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/aud/bel.h"
#include "core/com/com.h"
#include "core/sys/version.h"
#include "core/term/grid.h"
#include "core/term/term.h"
#include "core/term/vterm.h"
#include "core/term/vterm_mouse.h"
#include "core/vga/pixel_format.h"
#include "host/host.h"
#include "machine.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// A VT420 as xterm is one: the VT420's margins, rectangles, reports and
// character sets (DEC Special Graphics and DEC Technical, in G0 to G3), with
// what xterm adds: 256 colors and truecolor, the alternate screen, the
// dynamic colors of OSC 4/10/11/12/17/19, bracketed paste, and DECRQSS, which is
// how a program finds kitty's underlines. From SyncTERM it takes DECSCS,
// the speed ANSI art is drawn at. The parser follows the DEC/xterm
// state machine (vt100.net), so unknown sequences and strings are taken
// apart the way xterm does. Inside a sequence BS-SI and BEL act and the
// sequence goes on, as in xterm; any other control ends it silently, as in
// Linux. Controls are 7-bit: bytes 0x80-0xFF are always glyphs of the code
// page, so there are no C1 controls and no UTF-8.
//
// This is the parser and everything that is the same at every size: the
// modes, the pens, the character sets and the queries. What moves the cursor
// or the rows it hands to each grid (grid.c).

/* The longest answer the terminal builds for a query: DECRQSS's of a pen
 * with every attribute and three RGB colors is 84 bytes. Replies snprintf
 * into a buffer this size and drop the reply if it would not fit, so this
 * bounds what a program can be told, not what the console can hold. */
#define TERM_REPLY_MAX 96

/* The C0 controls, as bitmaps of their codes. Linux acts on the ACTION set
 * and draws the rest as glyphs. With CRM (CSI 3 h) it draws everything but
 * the ALWAYS set. Inside a sequence the IN_SEQ set runs and
 * the sequence goes on, as in xterm.
 *
 * ENQ (0x05) is drawn, on purpose, and is not in ACTION. A VT100 and xterm
 * answer it with the answerback message and draw nothing. Here it is the
 * code page's club, one of the four card suits at 0x03 to 0x06, which a DOS
 * machine prints and ANSI art uses. An answerback would be empty, so acting
 * on ENQ would gain nothing and lose the club alone of the four. */
#define TERM_C0_ACTION 0x0D00FF81u
#define TERM_C0_ALWAYS 0x0800F501u
#define TERM_C0_IN_SEQ 0x0000FF80u
#define TERM_C0_CAN 0x18
#define TERM_C0_SUB 0x1A
#define TERM_C0_ESC 0x1B
#define TERM_DEL 0x7F

/* ---- the grids --------------------------------------------------------- */

// Hand what moves the cursor or the rows to every grid.
static void term_grids(term_t *t, grid_op_t op, uint8_t ch)
{
    for (uint8_t i = 0; i < t->grid_count; i++)
        grid_do(t, t->grids[i], op, ch);
}

// Show the primary or the alternate screen: the pen, and each grid's cursor
// and line sizes, are that screen's from now on.
void term_show(term_t *t, bool alt)
{
    t->alt_active = alt;
    t->cur = &t->pen[alt];
    for (uint8_t i = 0; i < t->grid_count; i++)
    {
        term_grid_t *g = t->grids[i];
        g->shown = &g->screen[alt];
    }
}

/* ---- resets ------------------------------------------------------------ */

// The power-up pen: SGR 0, ASCII in G0 and G1, origin mode off. It is also
// what DECRC restores when nothing was saved.
static void term_default_pen(term_pen_t *pen)
{
    memset(pen, 0, sizeof *pen);
}

static void term_reset_parser(term_t *t)
{
    t->ansi_state = ansi_state_ground;
    t->csi_intermediate = 0;
    t->osc_pending = false;
    t->dcs_pending = false;
    t->rep_valid = false;
}

// Everything RIS and the system's soft reset share: every mode and setting,
// the colors, the tab stops, the margins, both pens and both saved cursors,
// and the blinks restarted in step. The alternate screen is dropped and
// erased. Only the size, the code page, the primary screen (its cells and
// line sizes) and the cursor's position are left. New state added later
// joins this list.
static void term_reset_core(term_t *t)
{
    term_show(t, false);
    t->autowrap = true;
    t->insert_mode = false;
    t->newline_mode = false;
    t->disp_ctrl = false;
    t->vt52 = false;
    t->app_cursor = false;
    t->app_keypad = false;
    t->backarrow_bs = false;
    t->autorepeat = true;
    t->ice_colors = false;
    t->blink_off = false;
    t->bracketed_paste = false;
    t->mouse_event = TERM_MOUSE_OFF;
    t->mouse_form = TERM_MOUSE_FORM_X10;
    t->focus_events = false;
    t->alt_scroll = false;
    t->locator = (term_locator_t){0};
    t->modify_other_keys = 0;
    t->format_other_keys = false;
    t->lr_margins = false;
    t->rect_attrs = false;
    t->level = 64;
    t->protect_mode = TERM_PROTECT_OFF;
    t->erase_all = false;
    t->reverse_screen = false;
    t->smooth_scroll = false;
    t->smooth_released = false;
    t->cursor_enabled = true;
    t->cursor_style = 0;
    t->speed = 0;
    term_reset_parser(t);
    for (int s = 0; s < 2; s++)
    {
        term_default_pen(&t->pen[s]);
        term_default_pen(&t->saved[s]);
        t->has_saved[s] = false;
    }
    vterm_reset(t);
    term_grids(t, GRID_RESET, 0);
}

void term_RIS(term_t *t)
{
    t->ris_count++;
    term_reset_core(t);
    term_grids(t, GRID_CLEAR, 0);
    term_grids(t, GRID_HOME, 0);
}

void term_RIS_no_clear(term_t *t)
{
    term_reset_core(t);
    term_grids(t, GRID_STAY, 0);
}

// DECSTR, CSI ! p: the soft reset a program sends. It resets the modes on
// DEC's list -- IRM, DECOM, DECAWM (to our default, on), DECTCEM, DECCKM,
// the keypad mode, the character sets, SGR, the margins and the saved cursor
// -- and ends a pending wrap, but leaves the cursor where it is. DECLRMM
// resets with the margins, as on xterm. The pen's protection goes with SGR,
// and no erase spares a protected cell until a DECSCA or SPA again, as on
// xterm. The cursor style, iCE colors, autorepeat, the mouse's events and
// form, focus events, alternate scroll, the DEC locator's settings, the
// palette, the tab stops and the screen are left alone, as on xterm.
static void term_out_DECSTR(term_t *t)
{
    t->protect_mode = TERM_PROTECT_OFF;
    t->lr_margins = false;
    t->insert_mode = false;
    t->app_cursor = false;
    t->app_keypad = false;
    t->autowrap = true;
    t->cursor_enabled = true;
    term_default_pen(term_pen(t));
    for (int s = 0; s < 2; s++)
    {
        term_default_pen(&t->saved[s]);
        t->has_saved[s] = false;
    }
    term_grids(t, GRID_DECSTR, 0);
}

// DECSCL, CSI Pl ; Pc " p: the conformance level, 61 for a VT100 to 64
// for a VT420, and a soft reset, as on xterm and in DEC STD 070. Controls
// are always 7-bit, whatever Pc asks. The level is only reported: the
// terminal does as a VT420 at any of them.
static void term_out_DECSCL(term_t *t)
{
    const uint16_t level = t->csi_param[0];
    if (level < 61 || level > 64)
        return;
    term_out_DECSTR(t);
    t->level = (uint8_t)level;
}

void term_add_grid(term_t *t, term_grid_t *g, const term_grid_t *from,
                   uint8_t *lines, uint8_t rows)
{
    assert(t->grid_count < TERM_MAX_GRIDS);
    term_grid_copy(g, from, lines, rows);
    t->grids[t->grid_count++] = g;
}

void term_drop_grid(term_t *t, term_grid_t *g)
{
    for (uint8_t i = 0; i < t->grid_count; i++)
        if (t->grids[i] == g)
        {
            for (; i + 1 < t->grid_count; i++)
                t->grids[i] = t->grids[i + 1];
            t->grid_count--;
            return;
        }
}

/* ---- jobs -------------------------------------------------------------- */

bool term_job_pending(const term_t *t)
{
    for (uint8_t i = 0; i < t->grid_count; i++)
        for (int s = 0; s < 2; s++)
            if (screen_job_pending(&t->grids[i]->screen[s]))
                return true;
    return false;
}

void term_job_step(term_t *t, unsigned rows)
{
    for (uint8_t i = 0; i < t->grid_count; i++)
        for (int s = 0; s < 2; s++)
        {
            screen_t *sc = &t->grids[i]->screen[s];
            for (; rows && screen_job_pending(sc); rows--)
                screen_job_step(sc, 1);
        }
}

void term_job_finish(term_t *t)
{
    for (uint8_t i = 0; i < t->grid_count; i++)
        for (int s = 0; s < 2; s++)
            screen_job_finish(&t->grids[i]->screen[s]);
}

void term_init(term_t *t, term_grid_t *const *grids, uint8_t count)
{
    assert(count <= TERM_MAX_GRIDS);
    memset(t, 0, sizeof *t);
    for (uint8_t i = 0; i < count; i++)
        t->grids[i] = grids[i];
    t->grid_count = count;
    term_RIS(t);
}

/* ---- saved cursor and screens ------------------------------------------ */

// DECSC (ESC 7, CSI s without DECLRMM, ?1048 h): save the cursor, its pen, the pending wrap
// and the character sets in the showing screen's slot. Each screen has its
// own.
static void term_save_cursor(term_t *t)
{
    t->saved[t->alt_active] = *term_pen(t);
    t->has_saved[t->alt_active] = true;
    term_grids(t, GRID_SAVE, 0);
}

// DECRC (ESC 8, CSI u, ?1048 l): restore them. With nothing saved the slot
// holds the defaults: home, SGR 0, ASCII, origin mode off.
static void term_restore_cursor(term_t *t)
{
    *term_pen(t) = t->saved[t->alt_active];
    term_grids(t, GRID_RESTORE, 0);
}

// Enter the alternate screen. The cursor and its pen come along, as in xterm,
// where they belong to the terminal and not to a screen. ?1049 clears it.
static void term_enter_alt(term_t *t, bool clear)
{
#if TERM_ALT_SCREEN
    if (!t->alt_active)
    {
        t->pen[1] = t->pen[0];
        term_grids(t, GRID_ALT_IN, 0);
        term_show(t, true);
    }
    if (clear)
        term_grids(t, GRID_CLEAR, 0);
    term_grids(t, GRID_STAY, 0);
#else
    /* No second screen on this machine: a full-screen program draws on the
     * primary and leaves its output behind, as on a terminal without one. */
    (void)t;
    (void)clear;
#endif
}

// Leave the alternate screen, the cursor coming back along with it. ?1047
// clears the alternate screen first; ?1049 restores the cursor instead.
static void term_leave_alt(term_t *t, bool clear, bool restore)
{
#if TERM_ALT_SCREEN
    if (!t->alt_active)
    {
        // ?1049 l on the primary screen still restores the cursor, as in
        // xterm.
        if (restore)
            term_restore_cursor(t);
        return;
    }
    if (clear)
        term_grids(t, GRID_CLEAR, 0);
    if (!restore)
    {
        t->pen[0] = t->pen[1];
        term_grids(t, GRID_ALT_OUT, 0);
    }
    term_show(t, false);
#else
    (void)clear;
#endif
    if (restore)
        term_restore_cursor(t);
    else
        term_grids(t, GRID_STAY, 0);
}

/* ---- SGR --------------------------------------------------------------- */

// Read the color of SGR 38, 48 or 58 starting at param i, with `subs` colon
// sub-parameters after it. Returns how many params after i were taken; kind
// is TERM_COLOR_DEFAULT when they named no color, in which case the pen keeps
// its color.
//   38;5;N  38:5:N            palette N; nothing for N > 255
//   38;2;r;g;b  38:2::r:g:b  38:2:r:g:b   truecolor; nothing for a channel > 255;
//                                         channels is where its three are
// An unknown or cut-off form is taken whole, so its numbers are never run as
// SGR codes of their own.
static uint8_t term_sgr_color(const term_t *t, uint8_t i, uint8_t subs,
                              uint8_t *kind, uint16_t *value, const uint16_t **channels)
{
    const uint16_t *p = t->csi_param;
    uint8_t avail = subs ? subs : (uint8_t)(t->csi_param_count - 1 - i);
    *kind = TERM_COLOR_DEFAULT;
    if (!avail)
        return 0;
    uint8_t want = 1;
    const uint16_t *rgb = NULL;
    switch (p[i + 1])
    {
    case 5:
        want = 2;
        if (avail >= 2 && p[i + 2] < 256)
        {
            *kind = TERM_COLOR_INDEX;
            *value = p[i + 2];
        }
        break;
    case 2:
        want = 4;
        if (subs >= 5)
            rgb = &p[i + 3];
        else if (avail >= 4)
            rgb = &p[i + 2];
        if (rgb && rgb[0] < 256 && rgb[1] < 256 && rgb[2] < 256)
        {
            *kind = TERM_COLOR_RGB;
            *channels = rgb;
            *value = SCANVIDEO_ALPHA_MASK | SCANVIDEO_PIXEL_FROM_RGB8(rgb[0], rgb[1], rgb[2]);
        }
        break;
    }
    if (subs)
        return subs;
    return want < avail ? want : avail;
}

static void term_sgr_reset(term_pen_t *cur)
{
    cur->bold = false;
    cur->faint = false;
    cur->reverse = false;
    cur->conceal = false;
    cur->sgr_attr = 0;
    cur->fg.kind = TERM_COLOR_DEFAULT;
    cur->bg.kind = TERM_COLOR_DEFAULT;
    memset(&cur->ul, 0, sizeof cur->ul);
    cur->ul_set = false;
}

static void term_out_SGR(term_t *t)
{
    term_pen_t *cur = term_pen(t);
    uint8_t count = t->csi_param_count;
    for (uint8_t i = 0; i < count;)
    {
        uint16_t param = t->csi_param[i];
        // The colon sub-parameters that belong to this one.
        uint8_t subs = 0;
        while (i + subs + 1 < count && t->csi_separator[i + subs] == ':')
            subs++;
        uint8_t used = subs;
        switch (param)
        {
        case 0: // reset
            term_sgr_reset(cur);
            break;
        case 1: // bold intensity
            cur->bold = true;
            break;
        case 2: // faint: each channel halved
            cur->faint = true;
            break;
        case 3: // italic (renders only in 8x16 mode; 8x8 has no italic font)
            cur->sgr_attr |= TERM_ATTR_ITALIC;
            break;
        case 4: // underline; kitty's 4:n picks a style
        {
            uint16_t style = subs ? t->csi_param[i + 1] : TERM_UL_SINGLE;
            cur->sgr_attr &= (uint8_t)~TERM_ATTR_UL_MASK;
            if (style <= TERM_UL_DASHED)
                cur->sgr_attr |= (uint8_t)TERM_ATTR_UL(style);
            break;
        }
        case 5: // slow blink (~1.5 Hz)
            cur->sgr_attr = (uint8_t)((cur->sgr_attr & ~TERM_ATTR_ANY_BLINK) | TERM_ATTR_BLINK);
            break;
        case 6: // rapid blink (~3 Hz)
            cur->sgr_attr = (uint8_t)((cur->sgr_attr & ~TERM_ATTR_ANY_BLINK) | TERM_ATTR_BLINK_FAST);
            break;
        case 7: // reverse
            cur->reverse = true;
            break;
        case 8: // conceal
            cur->conceal = true;
            break;
        case 9: // strikethrough
            cur->sgr_attr |= TERM_ATTR_STRIKE;
            break;
        case 21: // double underline (ECMA-48, xterm)
            cur->sgr_attr = (uint8_t)((cur->sgr_attr & ~TERM_ATTR_UL_MASK) |
                                       TERM_ATTR_UL(TERM_UL_DOUBLE));
            break;
        case 22: // normal intensity: cancels both bold and faint
            cur->bold = false;
            cur->faint = false;
            break;
        case 23: // italic off
            cur->sgr_attr &= (uint8_t)~TERM_ATTR_ITALIC;
            break;
        case 24: // underline off
            cur->sgr_attr &= (uint8_t)~TERM_ATTR_UL_MASK;
            break;
        case 25: // not blink (clears slow and rapid)
            cur->sgr_attr &= (uint8_t)~TERM_ATTR_ANY_BLINK;
            break;
        case 27: // reverse off
            cur->reverse = false;
            break;
        case 28: // conceal off
            cur->conceal = false;
            break;
        case 29: // strikethrough off
            cur->sgr_attr &= (uint8_t)~TERM_ATTR_STRIKE;
            break;
        case 30:
        case 31:
        case 32:
        case 33: // foreground color
        case 34:
        case 35:
        case 36:
        case 37:
            cur->fg.kind = TERM_COLOR_INDEX;
            cur->fg.index = (uint8_t)(param - 30);
            break;
        case 38:
        case 48:
        case 58:
        {
            uint8_t kind;
            uint16_t value = 0;
            const uint16_t *rgb = NULL;
            used = term_sgr_color(t, i, subs, &kind, &value, &rgb);
            if (kind == TERM_COLOR_DEFAULT)
                break;
            term_color_t *dst = param == 38 ? &cur->fg : param == 48 ? &cur->bg : &cur->ul;
            dst->kind = kind;
            dst->index = (uint8_t)value;
            dst->rgb = value;
            if (kind == TERM_COLOR_RGB)
            {
                dst->r = (uint8_t)rgb[0];
                dst->g = (uint8_t)rgb[1];
                dst->b = (uint8_t)rgb[2];
            }
            if (param == 58)
                cur->ul_set = true;
            break;
        }
        case 39: // default foreground
            cur->fg.kind = TERM_COLOR_DEFAULT;
            break;
        case 40:
        case 41:
        case 42:
        case 43: // background color
        case 44:
        case 45:
        case 46:
        case 47:
            cur->bg.kind = TERM_COLOR_INDEX;
            cur->bg.index = (uint8_t)(param - 40);
            break;
        case 49: // default background
            cur->bg.kind = TERM_COLOR_DEFAULT;
            break;
        case 53: // overline
            cur->sgr_attr |= TERM_ATTR_OVERLINE;
            break;
        case 55: // overline off
            cur->sgr_attr &= (uint8_t)~TERM_ATTR_OVERLINE;
            break;
        case 59: // default underline color
            cur->ul_set = false;
            break;
        case 90:
        case 91:
        case 92:
        case 93: // bright foreground color
        case 94:
        case 95:
        case 96:
        case 97:
            // The bright palette entry itself, so SGR 22 leaves it bright,
            // as xterm does.
            cur->fg.kind = TERM_COLOR_INDEX;
            cur->fg.index = (uint8_t)(param - 90 + 8);
            break;
        case 100:
        case 101:
        case 102:
        case 103: // bright background color
        case 104:
        case 105:
        case 106:
        case 107:
            cur->bg.kind = TERM_COLOR_INDEX;
            cur->bg.index = (uint8_t)(param - 100 + 8);
            break;
        }
        i = (uint8_t)(i + 1 + used);
    }
}

/* ---- replies ----------------------------------------------------------- */

static void term_replyf(const char *fmt, unsigned a, unsigned b, unsigned c)
{
    char buf[TERM_REPLY_MAX];
    int n = snprintf(buf, sizeof(buf), fmt, a, b, c);
    if (n > 0 && n < (int)sizeof(buf))
        com_reply(buf, (size_t)n);
}

#define TERM_REPLY(lit) com_reply((lit), sizeof(lit) - 1)

// Primary DA: a VT420 (64) with selective erase (6), horizontal scrolling
// and the left and right margins (21), ANSI color (22), the rectangle
// editing (28) and the DEC locator (29). Not soft fonts (7), user-defined
// keys (8) or the national sets (9), which it has not.
#define TERM_DA1 "\33[?64;6;21;22;28;29c"

// Device Status Report, CSI Ps n: 5 status, 6 cursor position. The DEC
// forms, CSI ? Ps n, answer as xterm's VT420 does: 6 is DECXCPR, the
// position and the page, always 1; 15, there is no printer; 25, the
// user-defined keys, which the console has none of, are unlocked; 26, a
// North American LK201 keyboard, ready; 55, the locator is ready, and 56,
// it is a mouse; 62, no room for macros (DECMSR); 63, the macros' checksum,
// of none (DECCKSR); 75, no errors; 85, sessions are not configured.
static void term_out_DSR(term_t *t, bool private)
{
    switch (t->csi_param[0])
    {
    case 5:
        if (private)
            TERM_REPLY("\33[?0n");
        else
            TERM_REPLY("\33[0n");
        break;
    case 6:
    {
        const term_grid_t *g = vterm_get_shown(t);
        const term_pos_t *pos = term_pos(g);
        unsigned y = pos->y, x = pos->x;
        // Relative to the margins under DECOM, guarded so a cursor outside
        // them reports 1 rather than underflowing.
        if (term_pen(t)->origin_mode)
        {
            y = (y >= g->margin_top) ? (y - g->margin_top) : 0;
            x = (x >= g->margin_left) ? (x - g->margin_left) : 0;
        }
        term_replyf(private ? "\33[?%u;%u;1R" : "\33[%u;%uR", y + 1, x + 1, 0);
        break;
    }
    }
    if (!private)
        return;
    switch (t->csi_param[0])
    {
    case 15:
        TERM_REPLY("\33[?13n");
        break;
    case 25:
        TERM_REPLY("\33[?20n");
        break;
    case 26:
        TERM_REPLY("\33[?27;1;0;0n");
        break;
    case 55:
        TERM_REPLY("\33[?50n");
        break;
    case 56:
        TERM_REPLY("\33[?57;1n");
        break;
    case 62:
        TERM_REPLY("\33[0000*{");
        break;
    case 63:
        term_replyf("\33P%u!~0000\33\\", t->csi_param_count > 1 ? t->csi_param[1] : 0, 0, 0);
        break;
    case 75:
        TERM_REPLY("\33[?70n");
        break;
    case 85:
        TERM_REPLY("\33[?83n");
        break;
    }
}

// XTVERSION, CSI > q: the console's name and its firmware's version, so a
// program need not guess the terminal from its device attributes.
static void term_out_XTVERSION(void)
{
    char buf[TERM_REPLY_MAX];
    int n = snprintf(buf, sizeof(buf), "\33P>|RP6502(%s)\33\\", version_bare());
    if (n > 0 && n < (int)sizeof(buf))
        com_reply(buf, (size_t)n);
}

// xterm's window reports, CSI Ps t, of the ones that mean something here.
// Linux answers none of them.
static void term_out_window(term_t *t)
{
    if (t->csi_param_count > 1)
        return;
    const term_grid_t *g = vterm_get_shown(t);
    // The cell is the screen's font, whatever size the program set.
    unsigned cell = term_cell_height(vterm_get_shown(t));
    switch (t->csi_param[0])
    {
    case 13: // the window's position: there is no desktop window to place,
             // so the text area is at the top left of the display
        TERM_REPLY("\33[3;1;1t");
        break;
    case 11: // minimized? only an emulator's window can be
        if (vterm_minimized())
            TERM_REPLY("\33[2t");
        else
            TERM_REPLY("\33[1t");
        break;
    case 14: // text area in pixels
        term_replyf("\33[4;%u;%ut", g->height * cell, g->width * 8u, 0);
        break;
    case 16: // character cell in pixels
        term_replyf("\33[6;%u;%ut", cell, 8, 0);
        break;
    case 18: // text area in characters
        term_replyf("\33[8;%u;%ut", g->height, g->width, 0);
        break;
    case 19: // screen in characters
        term_replyf("\33[9;%u;%ut", g->height, g->width, 0);
        break;
    }
}

// The setting one of the mouse's DEC private modes is a value of, and that
// value: mouse_event for 9 and 1000 to 1003, mouse_form for 1005, 1006,
// 1015 and 1016. NULL for any other mode. Each setting's 0 is none: no
// events, and X10's form.
_Static_assert(TERM_MOUSE_OFF == 0 && TERM_MOUSE_FORM_X10 == 0, "a mouse setting's none is 0");
static uint8_t *term_mouse_setting(term_t *t, unsigned mode, uint8_t *value)
{
    if (mode == 9 || (mode >= 1000 && mode <= 1003))
    {
        *value = mode == 9 ? TERM_MOUSE_X10 : (uint8_t)(mode - 1000 + TERM_MOUSE_NORMAL);
        return &t->mouse_event;
    }
    if (mode == 1005 || mode == 1006 || mode == 1015 || mode == 1016)
    {
        *value = mode < 1015 ? (uint8_t)(mode - 1005 + TERM_MOUSE_FORM_UTF8)
                             : (uint8_t)(mode - 1015 + TERM_MOUSE_FORM_URXVT);
        return &t->mouse_form;
    }
    return NULL;
}

// Request Mode (DECRQM). Reply: CSI ? Ps ; Pm $ y (private) or CSI Ps ; Pm $ y
// (ANSI). Pm: 0 not recognized, 1 set, 2 reset, 3 permanently set,
// 4 permanently reset.
static void term_out_DECRQM(term_t *t, bool private)
{
    unsigned ps = t->csi_param[0];
    unsigned pm = 0;
    if (private)
    {
        switch (ps)
        {
        case 1: // DECCKM
            pm = t->app_cursor ? 1 : 2;
            break;
        case 2: // DECANM: ANSI mode, since this reply is ANSI
            pm = 1;
            break;
        case 3: // DECCOLM: 80 columns, and never 132. The 40-column screen is
                // neither of DECCOLM's two, so the mode is not reported there.
            pm = vterm_get_shown(t)->width == 80 ? 4 : 0;
            break;
        case 4: // DECSCLM
            pm = t->smooth_scroll ? 1 : 2;
            break;
        case 5: // DECSCNM
            pm = t->reverse_screen ? 1 : 2;
            break;
        case 6: // DECOM
            pm = term_pen(t)->origin_mode ? 1 : 2;
            break;
        case 7: // DECAWM
            pm = t->autowrap ? 1 : 2;
            break;
        case 8: // DECARM
            pm = t->autorepeat ? 1 : 2;
            break;
        case 12: // cursor blink
            pm = (t->cursor_style == 2 || t->cursor_style == 4 ||
                  t->cursor_style == 6)
                     ? 2
                     : 1;
            break;
        case 25: // DECTCEM
            pm = t->cursor_enabled ? 1 : 2;
            break;
        case 33: // iCE colors
            pm = t->ice_colors ? 1 : 2;
            break;
        case 35: // blink off
            pm = t->blink_off ? 1 : 2;
            break;
        case 40: // xterm's allow 80 to 132
            pm = t->allow_deccolm ? 1 : 2;
            break;
        case 66: // DECNKM
            pm = t->app_keypad ? 1 : 2;
            break;
        case 67: // DECBKM
            pm = t->backarrow_bs ? 1 : 2;
            break;
        case 69: // DECLRMM
            pm = t->lr_margins ? 1 : 2;
            break;
        case 2004: // bracketed paste
            pm = t->bracketed_paste ? 1 : 2;
            break;
        case 1004: // focus events, where the window can lose focus
            pm = !vterm_focusable() ? 4 : t->focus_events ? 1 : 2;
            break;
        case 1007: // alternate scroll
            pm = t->alt_scroll ? 1 : 2;
            break;
        case 47:
        case 1047:
        case 1049:
            pm = t->alt_active ? 1 : 2;
            break;
        case 1048:
            pm = t->has_saved[t->alt_active] ? 1 : 2;
            break;
        default: // the mouse's events and forms
        {
            uint8_t value;
            const uint8_t *setting = term_mouse_setting(t, ps, &value);
            if (setting)
                pm = *setting == value ? 1 : 2;
        }
        break;
        }
    }
    else
    {
        switch (ps)
        {
        case 2: // KAM: the keyboard is never locked
            pm = 4;
            break;
        case 3: // CRM: draw the controls
            pm = t->disp_ctrl ? 1 : 2;
            break;
        case 4: // IRM
            pm = t->insert_mode ? 1 : 2;
            break;
        case 6: // ERM
            pm = t->erase_all ? 1 : 2;
            break;
        case 12: // SRM: no local echo
            pm = 3;
            break;
        case 20: // LNM
            pm = t->newline_mode ? 1 : 2;
            break;
        }
    }
    term_replyf(private ? "\33[?%u;%u$y" : "\33[%u;%u$y", ps, pm, 0);
}

/* ---- the DEC locator ----------------------------------------------------
 *
 * The settings, as xterm keeps them (term_locator_t). Where the pointer is
 * and the reports are the console's mouse's (vterm_mouse.h): it is the one
 * with the pointer. */

// DECELR, CSI Ps ; Pu ' z: Ps 1 turns the locator on, 2 on for one report,
// and anything else off, whatever mouse events were set; Pu 1 gives
// positions in pixels, and anything else in cells. As xterm, turning it on
// ends the filter rectangle, and turning it off leaves the settings.
static void term_out_DECELR(term_t *t)
{
    const uint16_t ps = t->csi_param[0];
    if (ps < 1 || ps > 2)
    {
        t->mouse_event = TERM_MOUSE_OFF;
        return;
    }
    t->mouse_event = TERM_MOUSE_LOCATOR;
    t->locator.once = ps == 2;
    t->locator.pixels = t->csi_param_count > 1 && t->csi_param[1] == 1;
    t->locator.filter = false;
}

// DECSLE, CSI Ps ; ... ' {: the events the locator tells, a parameter at a
// time: 1 and 3 add a button going down and coming up, 2 and 4 take them
// away, and 0 takes both away and ends the filter rectangle. So only
// DECRQLP is answered after a 0.
static void term_out_DECSLE(term_t *t)
{
    term_locator_t *loc = &t->locator;
    for (uint8_t i = 0; i < t->csi_param_count; i++)
        switch (t->csi_param[i])
        {
        case 0:
            loc->events = 0;
            loc->filter = false;
            break;
        case 1:
            loc->events |= TERM_LOCATOR_DOWN;
            break;
        case 2:
            loc->events &= (uint8_t)~TERM_LOCATOR_DOWN;
            break;
        case 3:
            loc->events |= TERM_LOCATOR_UP;
            break;
        case 4:
            loc->events &= (uint8_t)~TERM_LOCATOR_UP;
            break;
        }
}

// DECEFR, CSI Pt ; Pl ; Pb ; Pr ' w: while the locator is on, a filter
// rectangle, its top, left, bottom and right in the locator's units, an
// edge left out or 0 where the locator is now. The console's mouse arms it,
// or tells at once that the locator is already outside it.
static void term_out_DECEFR(term_t *t)
{
    if (t->mouse_event != TERM_MOUSE_LOCATOR)
        return;
    term_locator_t *loc = &t->locator;
    uint16_t *const edge[4] = {&loc->top, &loc->left, &loc->bottom, &loc->right};
    for (uint8_t i = 0; i < 4; i++)
        *edge[i] = i < t->csi_param_count ? t->csi_param[i] : 0;
    vterm_mouse_filter();
}

// DECSCA, CSI Ps " q: 1 protects the cells the pen writes from DECSED and
// DECSEL, 0 and 2 do not. Any DECSCA makes those the erases that spare them,
// as on xterm, where the value only sets the pen.
static void term_out_DECSCA(term_t *t)
{
    uint16_t ps = t->csi_param[0];
    t->protect_mode = TERM_PROTECT_DEC;
    if (ps == 1)
        term_pen(t)->protect = true;
    else if (ps == 0 || ps == 2)
        term_pen(t)->protect = false;
}

// DECREQTPARM, CSI 0 x or CSI 1 x: the VT100's line settings -- no parity,
// 8 bits, the DECSCS speed both ways, clock multiplier 1, no flags. The
// VT100's speed codes run from 0 for 50 baud to 120 for 19200; 128 is
// xterm's next step, 38400, the fastest the report can say, so faster
// speeds and unlimited report 128. CSI 0 x asks for a report unsolicited
// reports may follow (2); CSI 1 x, for one only on request (3).
static void term_out_DECREQTPARM(term_t *t)
{
    static const uint8_t code[TERM_SPEED_MAX + 1] = {
        128, 48, 56, 64, 88, 104, 112, 120, 128, 128, 128, 128};
    uint16_t ps = t->csi_param[0];
    if (ps <= 1)
        term_replyf("\33[%u;1;1;%u;%u;1;0x", ps + 2u, code[t->speed], code[t->speed]);
}

// DECSCS, CSI Ps1 ; Ps2 * r, as SyncTERM has it: the speed the console's
// bytes reach the screen at, where DEC's VT510 sets a serial port's. Empty
// parameters are 0. Ps1 is the line, and only an empty, 0 or 1 (the host's
// transmit) is taken; Ps2 is the speed, 0 for unlimited. Any other
// sequence is ignored and the speed kept, as SyncTERM ignores it. RIS sets
// it back to unlimited, as SyncTERM's reset does; DECSTR leaves it, as on
// DEC.
static void term_out_DECSCS(term_t *t)
{
    const uint16_t ps2 = t->csi_param_count > 1 ? t->csi_param[1] : 0;
    if (t->csi_param[0] <= 1 && ps2 <= TERM_SPEED_MAX)
        t->speed = (uint8_t)ps2;
}

uint32_t term_speed(const term_t *t)
{
    static const uint32_t bps[TERM_SPEED_MAX + 1] = {
        0, 300, 600, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 76800, 115200};
    return bps[t->speed];
}

// A pen color as SGR sets it, for DECRQSS: 30-37 and 90-97 (or 40s and
// 100s) for the first sixteen palette entries, otherwise the colon forms
// 38:5:n and 38:2::r:g:b. `base` is 30, 40, or 0 for the underline's, which
// has only the colon forms. Returns the bytes written.
static int term_format_color(char *buf, size_t size, const term_color_t *c, unsigned base)
{
    unsigned ext = base ? base + 8 : 58;
    if (c->kind == TERM_COLOR_RGB)
        return snprintf(buf, size, ";%u:2::%u:%u:%u", ext, c->r, c->g, c->b);
    if (c->kind != TERM_COLOR_INDEX)
        return 0;
    if (base && c->index < 8)
        return snprintf(buf, size, ";%u", base + c->index);
    if (base && c->index < 16)
        return snprintf(buf, size, ";%u", base + 60 + c->index - 8);
    return snprintf(buf, size, ";%u:5:%u", ext, c->index);
}

// DECRQSS, DCS $ q Pt ST: what a setting is now, as the sequence that would
// set it. Pt is the end of that sequence: m for SGR, r for DECSTBM, s for
// DECSLRM, SP q for DECSCUSR, " q for DECSCA, * x for DECSACE, " p for
// DECSCL, with ;1 for 7-bit controls above a VT100, t, $ | and * | for
// the rows and columns (DECSLPP, DECSCPP and DECSNLS), which only say what
// they are, and * r for DECSCS, its Ps1 empty as SyncTERM answers it. The
// answer is DCS 1 $ r, the setting, Pt and ST; for any other Pt it is
// DCS 0 $ r ST, as on xterm. SGR is the pen, after a 0 as xterm has it: a
// program learns from it that an underline style or an RGB color it just
// set was taken, so those are in the colon forms a program sets them in.
static void term_out_DECRQSS(term_t *t, const char *pt, unsigned len)
{
    char buf[TERM_REPLY_MAX];
    const size_t size = sizeof(buf) - 2; // room for ST
    const term_pen_t *pen = term_pen(t);
    const term_grid_t *g = vterm_get_shown(t);
    int n = snprintf(buf, size, "\33P1$r");
    if (len == 1 && pt[0] == 'm')
    {
        const char *const flags[] = {";1", ";2", ";3", ";7", ";8", ";9", ";53"};
        const bool on[] = {pen->bold, pen->faint, pen->sgr_attr & TERM_ATTR_ITALIC,
                           pen->reverse, pen->conceal, pen->sgr_attr & TERM_ATTR_STRIKE,
                           pen->sgr_attr & TERM_ATTR_OVERLINE};
        const unsigned ul = (pen->sgr_attr & TERM_ATTR_UL_MASK) >> TERM_ATTR_UL_SHIFT;
        n += snprintf(buf + n, size - (size_t)n, "0");
        for (unsigned i = 0; i < 3; i++)
            if (on[i])
                n += snprintf(buf + n, size - (size_t)n, "%s", flags[i]);
        if (ul == TERM_UL_SINGLE)
            n += snprintf(buf + n, size - (size_t)n, ";4");
        else if (ul)
            n += snprintf(buf + n, size - (size_t)n, ";4:%u", ul);
        if (pen->sgr_attr & TERM_ATTR_BLINK)
            n += snprintf(buf + n, size - (size_t)n, ";5");
        if (pen->sgr_attr & TERM_ATTR_BLINK_FAST)
            n += snprintf(buf + n, size - (size_t)n, ";6");
        for (unsigned i = 3; i < 7; i++)
            if (on[i])
                n += snprintf(buf + n, size - (size_t)n, "%s", flags[i]);
        n += term_format_color(buf + n, size - (size_t)n, &pen->fg, 30);
        n += term_format_color(buf + n, size - (size_t)n, &pen->bg, 40);
        if (pen->ul_set)
            n += term_format_color(buf + n, size - (size_t)n, &pen->ul, 0);
        n += snprintf(buf + n, size - (size_t)n, "m");
    }
    else if (len == 1 && pt[0] == 'r')
        n += snprintf(buf + n, size - (size_t)n, "%u;%ur", g->margin_top + 1u, g->margin_bot + 1u);
    else if (len == 1 && pt[0] == 's')
        n += snprintf(buf + n, size - (size_t)n, "%u;%us", g->margin_left + 1u,
                      g->margin_right + 1u);
    else if (len == 2 && pt[0] == ' ' && pt[1] == 'q')
        n += snprintf(buf + n, size - (size_t)n, "%u q", t->cursor_style ? t->cursor_style : 1u);
    else if (len == 2 && pt[0] == '"' && pt[1] == 'q')
        n += snprintf(buf + n, size - (size_t)n, "%u\"q",
                      t->protect_mode == TERM_PROTECT_DEC && pen->protect ? 1u : 0u);
    else if (len == 2 && pt[0] == '*' && pt[1] == 'x')
        n += snprintf(buf + n, size - (size_t)n, "%u*x", t->rect_attrs ? 2u : 0u);
    else if (len == 2 && pt[0] == '"' && pt[1] == 'p')
        n += snprintf(buf + n, size - (size_t)n, t->level > 61 ? "%u;1\"p" : "%u\"p",
                      (unsigned)t->level);
    else if (len == 1 && pt[0] == 't')
        n += snprintf(buf + n, size - (size_t)n, "%ut", (unsigned)g->height);
    else if (len == 2 && pt[0] == '$' && pt[1] == '|')
        n += snprintf(buf + n, size - (size_t)n, "%u$|", (unsigned)g->width);
    else if (len == 2 && pt[0] == '*' && pt[1] == '|')
        n += snprintf(buf + n, size - (size_t)n, "%u*|", (unsigned)g->height);
    else if (len == 2 && pt[0] == '*' && pt[1] == 'r')
        n += snprintf(buf + n, size - (size_t)n, ";%u*r", (unsigned)t->speed);
    else
        n = snprintf(buf, size, "\33P0$r");
    if (n >= (int)size)
        return;
    buf[n++] = '\33';
    buf[n++] = '\\';
    com_reply(buf, (size_t)n);
}

/* ---- presentation state: DECRQPSR and DECRSPS ------------------------ */

// The final of a set's designation, as SCS gives it.
static char term_cs_final(uint8_t set)
{
    return set == TERM_CS_DEC ? '0' : set == TERM_CS_UK ? 'A' : set == TERM_CS_TECH ? '>' : 'B';
}

// DECRQPSR, CSI Ps $ w: 1 asks for the cursor (DECCIR), 2 for the tab
// stops (DECTABSR), as xterm answers them.
//
// DECCIR is DCS 1 $ u, then the row, the column and the page, 1; the pen's
// rendition, @ plus 8 for reverse, 4 blink, 2 underline and 1 bold; @ plus
// 1 for DECSCA's protection; @ plus 8 for a wrap pending, 4 for SS3, 2 for
// SS2 and 1 for origin mode; the set in GL and in GR, which is always 2, as
// on a VT420; @, as all four sets are of 94 characters; and the four sets'
// finals. The row and column are the screen's, not the margins'.
//
// DECTABSR is DCS 2 $ u and the tab stops' columns with / between.
static void term_out_DECRQPSR(term_t *t)
{
    const term_grid_t *g = vterm_get_shown(t);
    const term_pos_t *pos = term_pos(g);
    const term_pen_t *pen = term_pen(t);
    if (t->csi_param[0] == 1)
    {
        char buf[TERM_REPLY_MAX];
        const unsigned rend = 0x40u | (pen->reverse ? 8u : 0u) |
                              ((pen->sgr_attr & TERM_ATTR_ANY_BLINK) ? 4u : 0u) |
                              ((pen->sgr_attr & TERM_ATTR_UL_MASK) ? 2u : 0u) |
                              (pen->bold ? 1u : 0u);
        const unsigned att =
            0x40u | (t->protect_mode == TERM_PROTECT_DEC && pen->protect ? 1u : 0u);
        const unsigned flag = 0x40u | (pos->wrap_pending ? 8u : 0u) |
                              (pen->ss == 3 ? 4u : 0u) | (pen->ss == 2 ? 2u : 0u) |
                              (pen->origin_mode ? 1u : 0u);
        int n = snprintf(buf, sizeof buf, "\33P1$u%u;%u;1;%c;%c;%c;%u;2;@;%c%c%c%c\33\\",
                         pos->y + 1u, pos->x + 1u, rend, att, flag, (unsigned)pen->gl,
                         term_cs_final(pen->g[0]), term_cs_final(pen->g[1]),
                         term_cs_final(pen->g[2]), term_cs_final(pen->g[3]));
        if (n > 0 && n < (int)sizeof buf)
            com_reply(buf, (size_t)n);
    }
    else if (t->csi_param[0] == 2)
    {
        // A piece at a time: every column of a wide grid can be a stop.
        char buf[8];
        TERM_REPLY("\33P2$u");
        bool first = true;
        for (unsigned x = 0; x < g->width; x++)
            if (grid_tab_is_set(g, (uint8_t)x))
            {
                int n = snprintf(buf, sizeof buf, first ? "%u" : "/%u", x + 1u);
                com_reply(buf, (size_t)n);
                first = false;
            }
        TERM_REPLY("\33\\");
    }
}

// A byte of DECRSPS's DECCIR, DCS 1 $ t ... ST: the fields of DECCIR's
// report, which csi_param holds in turn, csi_param_count counting them.
// The first three and the sets in GL and GR are numbers; the rest a
// character each, with ; after each but the sets' finals, which run on to
// the end. A final with an intermediate, % & or ", is of a set this
// terminal has not, and leaves that one as it was. Anything else out of
// place spoils the lot (csi_colon).
static void term_cir_byte(term_t *t, uint8_t ch)
{
    uint8_t f = t->csi_param_count;
    if (f >= 13 || t->csi_colon)
    {
        t->csi_colon = true;
        return;
    }
    const bool number = f <= 2 || f == 6 || f == 7;
    if (f >= 9)
    {
        // The finals of G0 to G3: 0xFFFF is one this terminal has not.
        if (!t->csi_intermediate && (ch == '%' || ch == '&' || ch == '"'))
        {
            t->csi_intermediate = ch;
            return;
        }
        uint8_t set = 0xFF;
        if (!t->csi_intermediate)
            set = ch == '0'   ? TERM_CS_DEC
                  : ch == 'A' ? TERM_CS_UK
                  : ch == '>' ? TERM_CS_TECH
                  : ch == 'B' ? TERM_CS_ASCII
                              : 0xFF;
        t->csi_param[f] = set == 0xFF ? 0xFFFF : set;
        t->csi_intermediate = 0;
        t->csi_param_count++;
    }
    else if (ch == ';')
        t->csi_param_count++;
    else if (number && ch >= '0' && ch <= '9')
    {
        uint32_t v = t->csi_param[f] * 10u + (ch - '0');
        t->csi_param[f] = v > 0xFFFF ? 0xFFFF : (uint16_t)v;
    }
    else if (!number && !t->csi_param[f] && ch >= 0x40 && ch < 0x80)
        t->csi_param[f] = ch;
    else
        t->csi_colon = true;
}

// DECRSPS's DECCIR at its ST: the cursor, the pen's rendition and
// protection, the wrap pending, the single shift, origin mode, GL and the
// four sets, as DECCIR reported them. Nothing changes if any field is out
// of range, as on xterm.
static void term_restore_DECCIR(term_t *t)
{
    const uint16_t *f = t->csi_param;
    const term_grid_t *g = vterm_get_shown(t);
    if (t->csi_colon || t->csi_param_count != 13 || !f[0] || f[0] > g->height || !f[1] ||
        f[1] > g->width || f[2] != 1 || (f[3] & 0xF0) != 0x40 || (f[4] & 0xFE) != 0x40 ||
        (f[5] & 0xF0) != 0x40 || f[6] > 3 || f[7] > 3 || (f[5] & 6) == 6)
        return;
    term_pen_t *pen = term_pen(t);
    // The cursor goes as CUP takes it from the screen's corner, origin mode
    // after.
    const uint16_t rend = f[3], att = f[4], flag = f[5];
    pen->origin_mode = false;
    t->csi_param[0] = f[0];
    t->csi_param[1] = f[1];
    t->csi_param_count = 2;
    term_grids(t, GRID_CSI, 'H');
    pen->origin_mode = flag & 1;
    for (uint8_t i = 0; i < t->grid_count; i++)
        grid_restore_wrap(t->grids[i], (flag & 8) != 0);
    pen->reverse = (rend & 8) != 0;
    pen->bold = (rend & 1) != 0;
    pen->sgr_attr &= (uint8_t)~TERM_ATTR_ANY_BLINK;
    if (rend & 4)
        pen->sgr_attr |= TERM_ATTR_BLINK;
    if (!(rend & 2))
        pen->sgr_attr &= (uint8_t)~TERM_ATTR_UL_MASK;
    else if (!(pen->sgr_attr & TERM_ATTR_UL_MASK))
        pen->sgr_attr |= TERM_ATTR_UL(TERM_UL_SINGLE);
    if (att & 1)
        t->protect_mode = TERM_PROTECT_DEC;
    pen->protect = (att & 1) != 0;
    pen->ss = (flag & 4) ? 3 : (flag & 2) ? 2 : 0;
    pen->gl = (uint8_t)f[6];
    for (int i = 0; i < 4; i++)
        if (f[9 + i] != 0xFFFF)
            pen->g[i] = (uint8_t)f[9 + i];
}

// A byte of DECRSPS's DECTABSR, DCS 2 $ t ... ST: columns from 1 with /
// between, gathered into csi_param as a bitmap, the column so far in
// osc_index. Anything else spoils the lot (csi_colon).
static void term_tabs_byte(term_t *t, uint8_t ch)
{
    if (ch >= '0' && ch <= '9')
    {
        uint32_t v = t->osc_index * 10u + (ch - '0');
        t->osc_index = v > 0xFFFF ? 0xFFFF : (uint16_t)v;
    }
    else if (ch == '/')
    {
        if (t->osc_index >= 1 && t->osc_index <= 16u * 16u)
            t->csi_param[(t->osc_index - 1) >> 4] |= (uint16_t)(1u << ((t->osc_index - 1) & 15));
        t->osc_index = 0;
    }
    else
        t->csi_colon = true;
}

// DECRSPS's DECTABSR at its ST: the tab stops are the ones given, in every
// grid, each taking those within its width.
static void term_restore_DECTABSR(term_t *t)
{
    term_tabs_byte(t, '/');
    if (t->csi_colon)
        return;
    for (uint8_t i = 0; i < t->grid_count; i++)
        grid_set_tabs(t->grids[i], t->csi_param);
}

// xterm's key modifier options, of which the console has the one for the
// keys with no sequence of their own. The keyboard reads them (vtkey.c).
//   CSI > 4 ; n m   XTMODKEYS: modifyOtherKeys level n, 0 to 3
//   CSI > 4 ; n f   XTFMTKEYS: formatOtherKeys, 0 or 1
//   CSI > 4 n       XTUNMODKEYS: modifyOtherKeys off
// With no level the option is as a reset leaves it, and with no option at
// all every option is.
static void term_out_XTMODKEYS(term_t *t, uint8_t ch)
{
    const uint16_t option = t->csi_param[0];
    const bool given = t->csi_param_count > 1;
    const uint16_t value = given ? t->csi_param[1] : 0;
    if (option != 4 && (option || given || ch == 'n'))
        return;
    if (ch == 'f')
    {
        if (value <= 1)
            t->format_other_keys = value;
    }
    else if (ch == 'n')
        t->modify_other_keys = 0;
    else if (value <= 3)
        t->modify_other_keys = (uint8_t)value;
}

/* ---- modes ------------------------------------------------------------- */

// ?12 turns the cursor's blink on or off, as xterm does. It shares the
// DECSCUSR style: 2, 4 and 6 are the steady styles.
static void term_set_cursor_blink(term_t *t, bool blink)
{
    uint8_t s = t->cursor_style;
    if (blink && (s == 2 || s == 4 || s == 6))
        s--;
    else if (!blink && s == 0)
        s = 2;
    else if (!blink && (s & 1))
        s++;
    t->cursor_style = s;
}

// Set cursor style (CSI Ps SP q -- DECSCUSR). 0 = host default, 1/2 = block,
// 3/4 = underline, 5/6 = bar. Values past 6 are ignored.
static void term_out_DECSCUSR(term_t *t)
{
    uint16_t ps = t->csi_param[0];
    if (ps <= 6)
        t->cursor_style = (uint8_t)ps;
}

// SM and RM, the ANSI modes.
static void term_out_SM_RM(term_t *t, bool set)
{
    for (uint8_t i = 0; i < t->csi_param_count; i++)
    {
        switch (t->csi_param[i])
        {
        case 3: // CRM: draw the controls
            t->disp_ctrl = set;
            break;
        case 4: // IRM: insert mode
            t->insert_mode = set;
            break;
        case 6: // ERM: set, ED, EL and ECH erase guarded cells too
            t->erase_all = set;
            break;
        case 20: // LNM: new line mode
            t->newline_mode = set;
            break;
            // KAM (2) and SRM (12) are taken and ignored.
        }
    }
}

// DECSET and DECRST, the private modes.
static void term_out_DECSET(term_t *t, bool set)
{
    for (uint8_t i = 0; i < t->csi_param_count; i++)
    {
        switch (t->csi_param[i])
        {
        case 1: // DECCKM: the cursor keys send SS3
            t->app_cursor = set;
            break;
        case 3: // DECCOLM: with ?40, as xterm does where it may not resize:
                // the width stays, and the screen is erased, every line
                // single size, the margins whole and the cursor home
            if (t->allow_deccolm)
                term_grids(t, GRID_DECCOLM, 0);
            break;
        case 40: // xterm's allow 80 to 132: DECCOLM does what is above. As
                 // in xterm, a reset leaves it as it is.
            t->allow_deccolm = set;
            break;
        case 2: // DECANM: reset enters VT52 mode; ESC < leaves it
            if (!set)
            {
                t->vt52 = true;
                term_pen(t)->g[0] = TERM_CS_ASCII;
                term_pen(t)->g[1] = TERM_CS_ASCII;
                term_pen(t)->gl = 0;
                term_pen(t)->ss = 0;
            }
            break;
        case 4: // DECSCLM: smooth scroll
            t->smooth_scroll = set;
            t->smooth_released = false;
            break;
        case 5: // DECSCNM: the whole screen in reverse video
            t->reverse_screen = set;
            break;
        case 6: // DECOM
            term_pen(t)->origin_mode = set;
            term_grids(t, GRID_HOME, 0);
            break;
        case 7: // DECAWM (autowrap)
            t->autowrap = set;
            break;
        case 8: // DECARM: held keys repeat
            t->autorepeat = set;
            break;
        case 12: // cursor blink (AT&T 610)
            term_set_cursor_blink(t, set);
            break;
        case 25: // DECTCEM
            t->cursor_enabled = set;
            break;
        case 33: // SyncTERM's iCE colors: a cell SGR 5/6 write gets a bright background
            t->ice_colors = set;
            break;
        case 35: // SyncTERM's blink off: no cell blinks, those on the screen included
            t->blink_off = set;
            break;
        case 66: // DECNKM: the keypad mode, as ESC = and ESC >
            t->app_keypad = set;
            break;
        case 67: // DECBKM: Backspace sends BS, and Ctrl-Backspace DEL
            t->backarrow_bs = set;
            break;
        case 69: // DECLRMM: CSI s sets the left and right margins
            t->lr_margins = set;
            term_grids(t, GRID_LRMM, set);
            break;
        case 2004: // bracketed paste
            t->bracketed_paste = set;
            break;
        case 1004: // focus events, which a host that never loses focus
                   // keeps reset, as DECRQM answers
            t->focus_events = set && vterm_focusable();
            break;
        case 1007: // alternate scroll
            t->alt_scroll = set;
            break;
        case 47: /* the alternate screen, swap only */
            if (set)
                term_enter_alt(t, false);
            else
                term_leave_alt(t, false, false);
            break;
        case 1047: /* the alternate screen, cleared on leaving */
            if (set)
                term_enter_alt(t, false);
            else
                term_leave_alt(t, true, false);
            break;
        case 1048: /* DECSC and DECRC */
            if (set)
                term_save_cursor(t);
            else
                term_restore_cursor(t);
            break;
        case 1049: /* DECSC, then the alternate screen cleared (the modern default) */
            if (set)
            {
                term_save_cursor(t);
                term_enter_alt(t, true);
            }
            else
                term_leave_alt(t, false, true);
            break;
        default: // the mouse's events and forms
        {
            // Setting one replaces the others. Resetting any event tells
            // none, and resetting the form set goes back to X10's, while
            // resetting another form changes nothing, as xterm.
            uint8_t value;
            uint8_t *setting = term_mouse_setting(t, t->csi_param[i], &value);
            if (setting && (set || setting == &t->mouse_event || *setting == value))
                *setting = set ? value : 0;
        }
        break;
        }
    }
}

/* ---- OSC --------------------------------------------------------------- */

static int term_hex(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

// Read `len` hex digits at s, or -1 when one is not.
static long term_hex_run(const char *s, unsigned len)
{
    long v = 0;
    for (unsigned i = 0; i < len; i++)
    {
        int h = term_hex(s[i]);
        if (h < 0)
            return -1;
        v = v * 16 + h;
    }
    return v;
}

// An X11 color spec, the ones xterm takes for its dynamic colors: #rgb,
// #rrggbb, #rrrgggbbb, #rrrrggggbbbb, or rgb:r/g/b with 1-4 hex digits each,
// or rxvt-unicode's rgba:r/g/b/a, the same with an alpha. The pixel has one
// bit of alpha: opaque when the alpha is more than half, as COLOR_FROM_RGBA
// rounds it, and every spec without one is opaque.
static bool term_parse_color(const char *s, unsigned len, uint16_t *color)
{
    unsigned rgb[3];
    bool opaque = true;
    if (len >= 4 && s[0] == '#' && (len - 1) % 3 == 0 && len <= 13)
    {
        unsigned n = (len - 1) / 3;
        for (int c = 0; c < 3; c++)
        {
            long v = term_hex_run(&s[1 + c * n], n);
            if (v < 0)
                return false;
            rgb[c] = (unsigned)(n == 1 ? v * 17 : v >> (4 * (n - 2)));
        }
    }
    else if ((len > 4 && !memcmp(s, "rgb:", 4)) || (len > 5 && !memcmp(s, "rgba:", 5)))
    {
        const bool alpha = s[3] == 'a';
        unsigned at = alpha ? 5 : 4;
        for (int c = 0; c < (alpha ? 4 : 3); c++)
        {
            unsigned n = 0;
            while (at + n < len && s[at + n] != '/')
                n++;
            long v = (n >= 1 && n <= 4) ? term_hex_run(&s[at], n) : -1;
            if (v < 0)
                return false;
            const long max = (1L << (4 * n)) - 1;
            if (c < 3)
                rgb[c] = (unsigned)(v * 255 / max);
            else
                opaque = 2 * v > max;
            at += n + 1;
        }
        if (at != len + 1)
            return false;
    }
    else
        return false;
    *color = (opaque ? SCANVIDEO_ALPHA_MASK : 0) | SCANVIDEO_PIXEL_FROM_RGB8(rgb[0], rgb[1], rgb[2]);
    return true;
}

// A palette index of 0-255 in decimal, or -1.
static int term_parse_index(const char *s, unsigned len)
{
    if (!len || len > 3)
        return -1;
    int v = 0;
    for (unsigned i = 0; i < len; i++)
    {
        if (s[i] < '0' || s[i] > '9')
            return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v <= 255 ? v : -1;
}

// A color a program asked for with a "?" in place of a spec is answered when
// the OSC ends, because the answer ends as the OSC did, with BEL or ST. It
// is the color as it was when it was asked for, as on xterm.
static void term_osc_ask(term_t *t, unsigned which)
{
    if (t->osc_asks < TERM_OSC_ASK_MAX)
    {
        t->osc_ask[t->osc_asks].which = (uint16_t)which;
        t->osc_ask[t->osc_asks].color = vterm_get_color(t, which);
        t->osc_asks++;
    }
}

/* The dynamic colors of xterm's OSC 10 to 19 the console has, each at its
 * number less 10: the default foreground and background, the cursor's,
 * and the selection's background and text, 17 and 19. The pointer's (13
 * and 14) and the Tektronix window's (15, 16 and 18) it has not. OSC 110
 * to 119 reset the same colors.
 *
 * The second row is what each names under DECSCNM, as xterm's
 * ChangeColorsRequest, ResetColorsRequest and ReportColorRequest name it
 * then: its ReverseVideo swaps the default foreground and background but
 * not the selection's two, and its oppositeColor swaps the selection's two
 * but not the default foreground and background. Here DECSCNM swaps each
 * cell's two colors as it is drawn and no color that is kept, so the
 * default foreground xterm then has is the one kept as the background,
 * and the selection's two are each other's. */
static const uint16_t term_osc_dynamic[2][10] = {
    {VTERM_COLOR_FG, VTERM_COLOR_BG, VTERM_COLOR_CURSOR, 0, 0, 0, 0,
     VTERM_COLOR_HIGHLIGHT_BG, 0, VTERM_COLOR_HIGHLIGHT_FG},
    {VTERM_COLOR_BG, VTERM_COLOR_FG, VTERM_COLOR_CURSOR, 0, 0, 0, 0,
     VTERM_COLOR_HIGHLIGHT_FG, 0, VTERM_COLOR_HIGHLIGHT_BG},
};

_Static_assert(VTERM_COLORS == VTERM_COLOR_HIGHLIGHT_FG + 1,
               "every special color is a dynamic color of xterm's");

// The color OSC 10 to 19, or 110 to 119, names now, by its number less 10
// or 110, or 0 for one the console has not.
static unsigned term_osc_color(const term_t *t, unsigned n)
{
    return n < 10 ? term_osc_dynamic[t->reverse_screen][n] : 0;
}

// The OSC number of a color: 4 for an entry of the palette, else the
// dynamic color's that names it now, as xterm's ReportColorRequest answers.
static unsigned term_osc_number(const term_t *t, unsigned which)
{
    if (which < VTERM_PALETTE)
        return 4;
    unsigned n = 0;
    while (term_osc_color(t, n) != which)
        n++;
    return 10 + n;
}

// The answer: the OSC that would set the color, with each channel as four
// hex digits, as xterm answers. The console shows five bits of a channel,
// so those are the bits it gives back.
static void term_reply_color(const term_t *t, unsigned which, uint16_t color, const char *end)
{
    char buf[TERM_REPLY_MAX];
    const unsigned number = term_osc_number(t, which);
    const int entry = which < 256 ? (int)which : -1;
    const unsigned r = SCANVIDEO_R5_FROM_PIXEL(color) * 0xFFFFu / 31u;
    const unsigned g = SCANVIDEO_G5_FROM_PIXEL(color) * 0xFFFFu / 31u;
    const unsigned b = SCANVIDEO_B5_FROM_PIXEL(color) * 0xFFFFu / 31u;
    int n = snprintf(buf, sizeof(buf), "\33]%u", number);
    if (entry >= 0)
        n += snprintf(buf + n, sizeof(buf) - (size_t)n, ";%d", entry);
    n += snprintf(buf + n, sizeof(buf) - (size_t)n, ";rgb:%04x/%04x/%04x%s", r, g, b, end);
    if (n < (int)sizeof(buf))
        com_reply(buf, (size_t)n);
}

// One ';'-separated item of an OSC, applied as it ends.
//   OSC 4 ; N ; spec ; N ; spec ...   set palette entries
//   OSC 104 ; N ; N ...               reset palette entries
//   OSC 10 ; fg ; bg ; cursor ...     set the dynamic colors, each item the
//                                     next one up to 19, as xterm does,
//                                     those the console has not taken and
//                                     ignored
// A spec of "?" asks for the color instead. Under DECSCNM each dynamic
// color is the one xterm names then (term_osc_dynamic).
static void term_osc_item(term_t *t)
{
    unsigned len = t->osc_len;
    if (len > TERM_OSC_SPEC_MAX)
        len = 0; // too long: no item matches an empty one
    const char *s = t->osc_spec;
    const bool ask = len == 1 && s[0] == '?';
    uint16_t color;
    switch (t->osc_ps)
    {
    case 4:
        if (!(t->osc_item & 1))
        {
            int idx = term_parse_index(s, len);
            t->osc_index = idx < 0 ? 0xFFFF : (uint16_t)idx;
        }
        else if (t->osc_index < 256 && ask)
            term_osc_ask(t, t->osc_index);
        else if (t->osc_index < 256 && term_parse_color(s, len, &color))
            vterm_set_color(t, t->osc_index, color);
        break;
    case 104:
    {
        int idx = term_parse_index(s, len);
        if (idx >= 0)
            vterm_reset_color(t, (unsigned)idx);
        break;
    }
    case 10:
    case 11:
    case 12:
    case 13:
    case 14:
    case 15:
    case 16:
    case 17:
    case 18:
    case 19:
    {
        const unsigned number = t->osc_ps + t->osc_item;
        const unsigned which = term_osc_color(t, number - 10);
        if (!which)
            break;
        if (ask)
            term_osc_ask(t, which);
        else if (term_parse_color(s, len, &color))
            vterm_set_color(t, which, color);
        break;
    }
    }
}

// The OSC ended with BEL or ST: its last item, then the commands that act on
// the whole of it.
//   OSC 104   reset the palette     OSC 110   reset the default foreground
//   OSC 111   the default background  OSC 112   the cursor color
//   OSC 117   the selection's background  OSC 119   its text
// Under DECSCNM each of these is the color xterm resets then
// (term_osc_dynamic). Other commands, such as the titles, are taken and
// ignored.
static void term_osc_end(term_t *t, const char *end)
{
    t->rep_valid = false;
    if (t->osc_stage == 1)
    {
        term_osc_item(t);
        for (unsigned i = 0; i < t->osc_asks; i++)
            term_reply_color(t, t->osc_ask[i].which, t->osc_ask[i].color, end);
        t->osc_asks = 0;
    }
    else if (t->osc_stage == 0 && t->osc_ps == 104)
    {
        for (unsigned i = 0; i < 256; i++)
            vterm_reset_color(t, i);
    }
    else if (t->osc_stage == 0 && t->osc_ps >= 110)
    {
        const unsigned which = term_osc_color(t, t->osc_ps - 110);
        if (which)
            vterm_reset_color(t, which);
    }
}

static void term_osc_byte(term_t *t, uint8_t ch)
{
    if (ch == '\a')
    {
        t->ansi_state = ansi_state_ground;
        term_osc_end(t, "\a");
        return;
    }
    if (ch < 0x20)
        return; // other controls inside a string are ignored
    switch (t->osc_stage)
    {
    case 0: // the command number
        if (ch >= '0' && ch <= '9')
        {
            uint32_t v = t->osc_ps * 10u + (ch - '0');
            t->osc_ps = v > 0xFFFF ? 0xFFFF : (uint16_t)v;
            t->osc_len = 1;
        }
        else if (ch == ';')
        {
            t->osc_stage = 1;
            t->osc_len = 0;
            t->osc_item = 0;
        }
        else
            t->osc_stage = 2;
        break;
    case 1: // the items
        if (ch == ';')
        {
            term_osc_item(t);
            t->osc_len = 0;
            if (t->osc_item < 0xFF)
                t->osc_item++;
        }
        else if (t->osc_len < TERM_OSC_SPEC_MAX)
            t->osc_spec[t->osc_len++] = (char)ch;
        else
            t->osc_len = TERM_OSC_SPEC_MAX + 1;
        break;
    }
}

/* ---- the parser -------------------------------------------------------- */

// The C0 controls that act: from the ground state, and from inside a
// sequence for the ones in TERM_C0_IN_SEQ. NUL does nothing. A BEL that gets
// here is a bell to ring. One that ends an OSC never does: term_osc_byte
// takes it.
static void term_execute(term_t *t, uint8_t ch)
{
    t->rep_valid = false;
    switch (ch)
    {
    case '\a': // BEL
        bel_term();
        break;
    case '\b': // BS
    case '\t': // HT
    case '\n': // LF
    case '\v': // VT
    case '\f': // FF: all three are LF, as on a VT102 and in xterm and Linux
    case '\r': // CR
        term_grids(t, GRID_C0, ch);
        break;
    case 0x0E: // SO (LS1): G1 into GL
        term_pen(t)->gl = 1;
        break;
    case 0x0F: // SI (LS0): G0 into GL
        term_pen(t)->gl = 0;
        break;
    }
}

// A graphic character from the stream, which REP can repeat. A single
// shift is spent on it.
static void term_print(term_t *t, uint8_t byte)
{
    t->last_glyph = byte;
    t->last_ss = term_pen(t)->ss;
    t->rep_valid = true;
    term_grids(t, GRID_PRINT, byte);
    term_pen(t)->ss = 0;
}

// A byte in the ground state. Bytes 0x20-0x7E and 0x80-0xFF are glyphs. A C0
// control Linux has no action for is drawn too, and with CRM (CSI 3 h)
// every one but NUL, BS, LF, FF, CR, SO, SI and ESC is, DEL included. ENQ is
// drawn, the club: see TERM_C0_ACTION.
static void term_ground(term_t *t, uint8_t ch)
{
    if (ch >= 0x20 && ch != TERM_DEL)
        term_print(t, ch);
    else if (ch == TERM_DEL)
    {
        if (t->disp_ctrl)
            term_print(t, ch);
    }
    else if (t->disp_ctrl ? !(TERM_C0_ALWAYS & (1u << ch))
                          : !(TERM_C0_ACTION & (1u << ch)))
        term_print(t, ch);
    else
        term_execute(t, ch);
}

// A control or a byte past 0x7E inside an escape sequence. The controls of
// TERM_C0_IN_SEQ act and the sequence goes on; NUL and DEL are ignored; any
// other ends the sequence, silently, as in Linux. Returns false for an
// ordinary sequence byte. CAN, SUB and ESC never get here.
static bool term_seq_control(term_t *t, uint8_t ch)
{
    if (ch >= 0x20 && ch < TERM_DEL)
        return false;
    if (ch && ch != TERM_DEL)
    {
        if (ch < 0x20 && (TERM_C0_IN_SEQ & (1u << ch)))
            term_execute(t, ch);
        else
            t->ansi_state = ansi_state_ground;
    }
    return true;
}

// ESC ( F, ESC ) F, ESC * F and ESC + F: designate G0, G1, G2 or G3. U and
// K, Linux's null and user maps, are ASCII here; the national sets, DEC's
// alternate ROMs and the 96-character sets (ESC - F, ESC . F and ESC / F)
// are left as they were.
static void term_designate(uint8_t *g, uint8_t final)
{
    switch (final)
    {
    case 'B':
    case 'U':
    case 'K':
        *g = TERM_CS_ASCII;
        break;
    case '0':
        *g = TERM_CS_DEC;
        break;
    case 'A':
        *g = TERM_CS_UK;
        break;
    case '>':
        *g = TERM_CS_TECH;
        break;
    }
}

// The final byte of ESC I... F, a sequence with intermediates: the character
// set designations, and ESC # for the line sizes and DECALN. With left and
// right margins allowed (DECLRMM) every line is single size, as on a VT420
// and xterm. ESC % (UTF-8) and ESC SP (7/8-bit controls) are taken and
// ignored.
static void term_esc_int_final(term_t *t, uint8_t ch)
{
    t->ansi_state = ansi_state_ground;
    t->rep_valid = false;
    if (t->csi_intermediate >= '(' && t->csi_intermediate <= '+')
        term_designate(&term_pen(t)->g[t->csi_intermediate - '('], ch);
    else if (t->csi_intermediate == '#' && ch >= '3' && ch <= '8' && ch != '7' &&
             (ch == '8' || !t->lr_margins))
        term_grids(t, GRID_LINE, ch);
}

static void term_esc_int_byte(term_t *t, uint8_t ch)
{
    if (term_seq_control(t, ch))
        return;
    if (ch < 0x30)
        t->csi_intermediate = 0xFF; // a second intermediate: nothing we know
    else
        term_esc_int_final(t, ch);
}

static void term_start_csi(term_t *t)
{
    t->ansi_state = ansi_state_csi;
    t->csi_param_count = 0;
    t->csi_param[0] = 0;
    t->csi_separator[0] = 0;
    t->csi_private = 0;
    t->csi_intermediate = 0;
    t->csi_colon = false;
    t->csi_any = false;
}

static void term_start_osc(term_t *t)
{
    t->ansi_state = ansi_state_osc;
    t->osc_ps = 0;
    t->osc_stage = 0;
    t->osc_len = 0;
    t->osc_item = 0;
    t->osc_asks = 0;
}

// A byte of a DCS string. DECRQSS's are kept in osc_spec. DECRSPS's, which
// can be longer than that, are taken a byte at a time once their start,
// 1 $ t or 2 $ t, is in: their fields go in csi_param, the parser's while a
// string runs, and are acted on at the ST. Any other DCS, such as
// XTGETTCAP's, runs to its ST and is dropped.
static void term_dcs_keep(term_t *t, uint8_t ch)
{
    if (t->osc_len < TERM_OSC_SPEC_MAX)
        t->osc_spec[t->osc_len++] = (char)ch;
    else
        t->osc_len = TERM_OSC_SPEC_MAX + 1;
    if (t->osc_len == 3 && t->osc_spec[1] == '$' && t->osc_spec[2] == 't' &&
        (t->osc_spec[0] == '1' || t->osc_spec[0] == '2'))
    {
        memset(t->csi_param, 0, sizeof t->csi_param);
        t->csi_param_count = 0;
        t->csi_intermediate = 0;
        t->csi_colon = false;
        t->osc_index = 0;
        t->osc_stage = t->osc_spec[0] == '1' ? TERM_DCS_CIR : TERM_DCS_TABS;
    }
}

static void term_dcs_byte(term_t *t, uint8_t ch)
{
    if (ch < 0x20)
        return; // controls inside a string are ignored
    if (t->osc_stage == TERM_DCS_CIR)
        term_cir_byte(t, ch);
    else if (t->osc_stage == TERM_DCS_TABS)
        term_tabs_byte(t, ch);
    else
        term_dcs_keep(t, ch);
}

// The DCS ended with ST.
static void term_dcs_end(term_t *t)
{
    t->rep_valid = false;
    if (t->osc_stage == TERM_DCS_CIR)
        term_restore_DECCIR(t);
    else if (t->osc_stage == TERM_DCS_TABS)
        term_restore_DECTABSR(t);
    // A Pt that is empty or too long is one it has not, and is told so.
    else if (t->osc_len >= 2 && t->osc_spec[0] == '$' && t->osc_spec[1] == 'q')
        term_out_DECRQSS(t, &t->osc_spec[2], t->osc_len - 2u);
}

static void term_esc_byte(term_t *t, uint8_t ch)
{
    bool st = t->osc_pending;
    bool dcs = t->dcs_pending;
    t->osc_pending = false;
    t->dcs_pending = false;
    if (term_seq_control(t, ch))
        return;
    if (ch < 0x30)
    {
        t->ansi_state = ansi_state_esc_int;
        t->csi_intermediate = ch;
        return;
    }
    t->ansi_state = ansi_state_ground;
    if (ch != '[' && ch != ']')
        t->rep_valid = false;
    switch (ch)
    {
    case '[': // CSI
        term_start_csi(t);
        break;
    case ']': // OSC
        term_start_osc(t);
        break;
    case 'P': // DCS
        t->ansi_state = ansi_state_dcs;
        t->osc_len = 0;
        t->osc_stage = TERM_DCS_KEEP;
        break;
    case 'X': // SOS
    case '^': // PM
    case '_': // APC
        t->ansi_state = ansi_state_string;
        break;
    case '\\': // ST: the end of a string, which ends an OSC or a DCS
        if (st)
            term_osc_end(t, "\33\\");
        else if (dcs)
            term_dcs_end(t);
        break;
    case 'c': // RIS
        term_RIS(t);
        break;
    case 'D': // IND - Index (move down, scroll on margin_bot)
    case 'E': // NEL - Next Line (CR + IND)
    case 'H': // HTS - Horizontal Tab Set at current column
    case 'M': // RI
    case '6': // DECBI - Back Index
    case '9': // DECFI - Forward Index
        term_grids(t, GRID_ESC, ch);
        break;
    case '7': // DECSC
        term_save_cursor(t);
        break;
    case '8': // DECRC
        term_restore_cursor(t);
        break;
    case 'Z': // DECID: answered as Primary DA
        TERM_REPLY(TERM_DA1);
        break;
    case 'V': // SPA: the cells written from here are guarded
        t->protect_mode = TERM_PROTECT_ISO;
        term_pen(t)->protect = true;
        break;
    case 'W': // EPA: the guarded area ends
        term_pen(t)->protect = false;
        break;
    case '=': // DECKPAM: application keypad
        t->app_keypad = true;
        break;
    case '>': // DECKPNM: numeric keypad
        t->app_keypad = false;
        break;
    case 'N': // SS2: the next glyph from G2
        term_pen(t)->ss = 2;
        break;
    case 'O': // SS3: the next glyph from G3
        term_pen(t)->ss = 3;
        break;
    case 'n': // LS2: G2 into GL
        term_pen(t)->gl = 2;
        break;
    case 'o': // LS3: G3 into GL
        term_pen(t)->gl = 3;
        break;
        // LS1R, LS2R and LS3R (ESC ~, ESC } and ESC |) put a set in GR,
        // which is the code page's here, so they are taken and ignored.
    }
}

// The CSI sequences with no private marker and no intermediate. The ones
// that move the cursor or the rows go to every grid.
static void term_csi_dispatch(term_t *t, uint8_t ch)
{
    switch (ch)
    {
    case 'b': // REP: the last glyph again, if nothing came between
        if (t->rep_valid)
        {
            // The glyph again from the set it came from, single shift and
            // all, as in xterm.
            const uint8_t ss = term_pen(t)->ss;
            term_pen(t)->ss = t->last_ss;
            term_grids(t, GRID_REP, 0);
            term_pen(t)->ss = ss;
        }
        break;
    case 'c': // Primary DA
        if (!t->csi_param[0])
            TERM_REPLY(TERM_DA1);
        break;
    case 'h':
        term_out_SM_RM(t, true);
        break;
    case 'l':
        term_out_SM_RM(t, false);
        break;
    case 'm':
        term_out_SGR(t);
        break;
    case 'n':
        term_out_DSR(t, false);
        break;
    case 's': // DECSLRM with DECLRMM set; without, xterm's SCOSC, which is DECSC
        if (t->lr_margins)
            term_grids(t, GRID_CSI, ch);
        else if (t->csi_param_count == 1 && !t->csi_param[0])
            term_save_cursor(t);
        break;
    case 't':
        term_out_window(t);
        break;
    case 'T': // SD, but for highlight tracking's answer, which xterm tells
              // apart by more than one parameter or a first one of 0
        if (t->csi_param_count > 1 || (t->csi_any && !t->csi_param[0]))
        {
            // CSI func ; col ; row ; first ; last T, each from 1 but last,
            // which is one past, as xterm reads them.
            int p[5];
            for (uint8_t i = 0; i < 5; i++)
                p[i] = i < t->csi_param_count ? t->csi_param[i] : 0;
            vterm_mouse_track(p[0], p[1] - 1, (p[2] ? p[2] : 1) - 1, p[3] - 1, p[4] - 2);
        }
        else
            term_grids(t, GRID_CSI, ch);
        break;
    case 'u': // DECRC
        term_restore_cursor(t);
        break;
    case 'x':
        term_out_DECREQTPARM(t);
        break;
    case 'y': // DECTST: the power-up test is a reset; the loopbacks are ignored
        if (t->csi_param[0] == 2 && t->csi_param_count == 2 &&
            t->csi_param[1] == 1)
            term_RIS(t);
        break;
    default:
        term_grids(t, GRID_CSI, ch);
        break;
    }
    t->rep_valid = false;
}

static void term_csi_final(term_t *t, uint8_t ch)
{
    t->ansi_state = ansi_state_ground;
    if (t->csi_param_count < TERM_CSI_PARAM_MAX_LEN)
        t->csi_param_count++;
    if (t->csi_colon && ch != 'm')
        return; // ':' belongs to SGR alone
    uint8_t inter = t->csi_intermediate;
    switch (t->csi_private)
    {
    case 0:
        if (!inter)
        {
            term_csi_dispatch(t, ch);
            return;
        }
        if (inter == ' ' && ch == 'q')
            term_out_DECSCUSR(t);
        else if (inter == ' ' && (ch == '@' || ch == 'A'))
            term_grids(t, GRID_SHIFT, ch);
        else if (inter == '\'' && (ch == '}' || ch == '~')) // DECIC, DECDC
            term_grids(t, GRID_COLUMNS, ch);
        else if (inter == '\'' && ch == 'z')
            term_out_DECELR(t);
        else if (inter == '\'' && ch == '{')
            term_out_DECSLE(t);
        else if (inter == '\'' && ch == 'w')
            term_out_DECEFR(t);
        else if (inter == '\'' && ch == '|' && t->csi_param[0] < 2) // DECRQLP
            vterm_mouse_locate();
        else if (inter == '!' && ch == 'p')
            term_out_DECSTR(t);
        else if (inter == '"' && ch == 'p')
            term_out_DECSCL(t);
        else if (inter == '"' && ch == 'q')
            term_out_DECSCA(t);
        else if (inter == '$' && ch == 'p')
            term_out_DECRQM(t, false);
        else if (inter == '$' && ch == 'w')
            term_out_DECRQPSR(t);
        else if (inter == '$' && (ch == 'x' || ch == 'z' || ch == '{' || ch == 'v' ||
                                  ch == 'r' || ch == 't'))
            term_grids(t, GRID_RECT, ch);
        else if (inter == '*' && ch == 'x' && t->csi_param[0] <= 2)
            // DECSACE: DECCARA and DECRARA change a rectangle (2) or the
            // stream of cells from its first corner to its last (0, 1).
            t->rect_attrs = t->csi_param[0] == 2;
        else if (inter == '*' && ch == 'r')
            term_out_DECSCS(t);
        break;
    case '?':
        if (!inter && (ch == 'h' || ch == 'l'))
            term_out_DECSET(t, ch == 'h');
        else if (!inter && (ch == 'J' || ch == 'K')) // DECSED, DECSEL
            term_grids(t, GRID_SELECTIVE, ch);
        else if (inter == '$' && ch == 'p')
            term_out_DECRQM(t, true);
        else if (!inter && ch == 'n')
            term_out_DSR(t, true);
        else if (!inter && t->csi_param[0] == 4 && ch == 'm') // XTQMODKEYS
            term_replyf("\33[>4;%um", t->modify_other_keys, 0, 0);
        else if (!inter && t->csi_param[0] == 4 && ch == 'g') // XTQFMTKEYS
            term_replyf("\33[>4;%uf", t->format_other_keys, 0, 0);
        break;
    case '>':
        if (inter)
            break;
        if (ch == 'm' || ch == 'f' || ch == 'n')
            term_out_XTMODKEYS(t, ch);
        else if (t->csi_param[0])
            break;
        else if (ch == 'c') // Secondary DA: a VT420, firmware 1.0, no options
            TERM_REPLY("\33[>41;10;0c");
        else if (ch == 'q')
            term_out_XTVERSION();
        break;
    case '=': // Tertiary DA: a unit ID of zeros
        if (!inter && ch == 'c' && !t->csi_param[0])
            TERM_REPLY("\33P!|00000000\33\\");
        break;
    }
    t->rep_valid = false;
}

// A byte of a CSI sequence, after the introducer. Parameters are digits, ';'
// and ':' (0x30-0x3B); a private marker (0x3C-0x3F) counts only as the first
// byte; intermediates (0x20-0x2F) come after the parameters; the final byte
// (0x40-0x7E) runs it. Anything out of that order makes the sequence one to
// drop, through its final byte.
static void term_csi_byte(term_t *t, uint8_t ch)
{
    if (term_seq_control(t, ch))
        return;
    if (ch >= 0x40)
    {
        if (t->ansi_state == ansi_state_csi_ignore || t->csi_intermediate == 0xFF)
        {
            // Malformed, or doubled intermediates: nothing we know.
            t->ansi_state = ansi_state_ground;
            t->rep_valid = false;
        }
        else
            term_csi_final(t, ch);
        return;
    }
    if (t->ansi_state == ansi_state_csi_ignore)
        return;
    if (ch < 0x30)
    {
        t->csi_intermediate = t->csi_intermediate ? 0xFF : ch;
        return;
    }
    if (t->csi_intermediate)
    {
        t->ansi_state = ansi_state_csi_ignore; // a parameter after an intermediate
        return;
    }
    uint8_t i = t->csi_param_count;
    if (ch >= 0x3C)
    {
        if (t->csi_any)
            t->ansi_state = ansi_state_csi_ignore;
        else
            t->csi_private = ch;
        t->csi_any = true;
        return;
    }
    t->csi_any = true;
    if (ch == ';' || ch == ':')
    {
        if (ch == ':')
            t->csi_colon = true;
        if (i < TERM_CSI_PARAM_MAX_LEN)
        {
            t->csi_separator[i] = (char)ch;
            t->csi_param_count = ++i;
            if (i < TERM_CSI_PARAM_MAX_LEN)
            {
                t->csi_param[i] = 0;
                t->csi_separator[i] = 0;
            }
        }
        return;
    }
    if (i < TERM_CSI_PARAM_MAX_LEN)
    {
        uint32_t v = t->csi_param[i] * 10u + (ch - '0');
        t->csi_param[i] = v > 0xFFFF ? 0xFFFF : (uint16_t)v;
    }
}

/* ---- VT52 mode --------------------------------------------------------- */

// ESC and a letter in VT52 mode, as a VT102 takes them there.
static void term_vt52_byte(term_t *t, uint8_t ch)
{
    if (term_seq_control(t, ch))
        return;
    t->ansi_state = ansi_state_ground;
    t->rep_valid = false;
    switch (ch)
    {
    case 'A': // cursor up
    case 'B': // cursor down
    case 'C': // cursor right
    case 'D': // cursor left
    case 'H': // home
    case 'I': // reverse line feed
    case 'J': // erase to end of screen
    case 'K': // erase to end of line
        term_grids(t, GRID_VT52, ch);
        break;
    case 'F': // graphics mode: DEC Special Graphics, as the VT102 and xterm do
        term_pen(t)->g[0] = TERM_CS_DEC;
        term_pen(t)->gl = 0;
        break;
    case 'G': // ASCII mode
        term_pen(t)->g[0] = TERM_CS_ASCII;
        term_pen(t)->gl = 0;
        break;
    case 'Y': // direct cursor address: row and column, each plus 32
        t->ansi_state = ansi_state_vt52_row;
        break;
    case 'Z': // identify: a VT100 in VT52 mode
        TERM_REPLY("\33/Z");
        break;
    case '<': // ANSI mode
        t->vt52 = false;
        break;
    case '=': // alternate keypad mode
        t->app_keypad = true;
        break;
    case '>': // numeric keypad mode
        t->app_keypad = false;
        break;
    }
}

// The row and column of ESC Y. Either one off the screen leaves the cursor's
// alone.
static void term_vt52_address(term_t *t, uint8_t ch)
{
    if (term_seq_control(t, ch))
        return;
    if (t->ansi_state == ansi_state_vt52_row)
    {
        t->csi_param[0] = ch;
        t->ansi_state = ansi_state_vt52_col;
        return;
    }
    t->ansi_state = ansi_state_ground;
    t->rep_valid = false;
    term_grids(t, GRID_VT52_Y, ch);
}

void term_write(term_t *t, uint8_t ch)
{
    assert(!term_job_pending(t));
    ansi_state_t state = t->ansi_state;
    if (ch == TERM_C0_ESC)
    {
        // ESC starts a new sequence from any state; in an OSC or a DCS it
        // may be ST.
        t->osc_pending = (state == ansi_state_osc);
        t->dcs_pending = (state == ansi_state_dcs);
        t->ansi_state = t->vt52 ? ansi_state_vt52_esc : ansi_state_esc;
        return;
    }
    if (state != ansi_state_ground && (ch == TERM_C0_CAN || ch == TERM_C0_SUB))
    {
        // CAN and SUB abort a sequence or a string, silently. An OSC's items
        // apply as they arrive, so the colors keep what an aborted one set.
        t->ansi_state = ansi_state_ground;
        t->rep_valid = false;
        return;
    }
    switch (state)
    {
    case ansi_state_ground:
        term_ground(t, ch);
        break;
    case ansi_state_esc:
        term_esc_byte(t, ch);
        break;
    case ansi_state_esc_int:
        term_esc_int_byte(t, ch);
        break;
    case ansi_state_csi:
    case ansi_state_csi_ignore:
        term_csi_byte(t, ch);
        break;
    case ansi_state_osc:
        term_osc_byte(t, ch);
        break;
    case ansi_state_string:
        break;
    case ansi_state_dcs:
        term_dcs_byte(t, ch);
        break;
    case ansi_state_vt52_esc:
        term_vt52_byte(t, ch);
        break;
    case ansi_state_vt52_row:
    case ansi_state_vt52_col:
        term_vt52_address(t, ch);
        break;
    case ansi_state_count:
        break;
    }
}

// The byte's effect on g's region, as far as a smooth scroll still moving
// cares: true when it would scroll it again or set the margins.
static bool HOST_IN_RAM_FUNC term_byte_scrolls(const term_t *t, const term_grid_t *g, uint8_t ch)
{
    if (ch == TERM_C0_ESC)
        return false;
    ansi_state_t state = t->ansi_state;
    bool lf = ch == '\n' || ch == '\v' || ch == '\f';
    if (state == ansi_state_ground)
    {
        if (lf)
            return grid_index_scrolls(g);
        bool glyph = ch >= 0x20 ? ch != TERM_DEL || t->disp_ctrl
                     : t->disp_ctrl ? !(TERM_C0_ALWAYS & (1u << ch))
                                    : !(TERM_C0_ACTION & (1u << ch));
        return glyph && grid_glyph_scrolls(t, g);
    }
    // A line feed inside a sequence acts and the sequence goes on.
    if (ch < 0x20)
        return lf && (TERM_C0_IN_SEQ & (1u << ch)) && grid_index_scrolls(g);
    switch (state)
    {
    case ansi_state_esc:
        if (ch == 'D' || ch == 'E')
            return grid_index_scrolls(g);
        return ch == 'M' && grid_ri_scrolls(g);
    case ansi_state_vt52_esc:
        return ch == 'I' && grid_ri_scrolls(g);
    case ansi_state_csi:
        // DECSTBM waits, as on a VT100. So does REP, which can scroll many
        // times in one sequence.
        return (ch == 'r' || ch == 'b') && !t->csi_private && !t->csi_intermediate &&
               !t->csi_colon;
    default:
        return false;
    }
}

void term_release_smooth(term_t *t)
{
    t->smooth_released = true;
}

bool HOST_IN_RAM_FUNC term_holds(const term_t *t, uint8_t ch)
{
    if (t->smooth_released)
        return false;
    for (uint8_t i = 0; i < t->grid_count; i++)
        if (vterm_smooth_busy(t->grids[i]) && term_byte_scrolls(t, t->grids[i], ch))
            return true;
    return false;
}

/* ---- savestate ---------------------------------------------------------- */

/* Everything that indexes is bounded: the parser's counts their arrays, and
 * osc_len the spec it is filling. */
static bool term_pen_ok(const term_pen_t *pen)
{
    for (int i = 0; i < 4; i++)
        if (pen->g[i] >= TERM_CS_COUNT)
            return false;
    return pen->gl < 4 && (pen->ss == 0 || pen->ss == 2 || pen->ss == 3);
}

bool term_sst_ok(sst_cursor_t *c, const term_t *t)
{
    if (t->ansi_state >= ansi_state_count || t->protect_mode > TERM_PROTECT_ISO ||
        t->level < 61 || t->level > 64 || t->osc_stage > 2 ||
        (t->last_ss != 0 && t->last_ss != 2 && t->last_ss != 3) || !term_pen_ok(&t->pen[0]) || !term_pen_ok(&t->pen[1]) ||
        !term_pen_ok(&t->saved[0]) || !term_pen_ok(&t->saved[1]) ||
        t->modify_other_keys > 3 || t->speed > TERM_SPEED_MAX ||
        t->mouse_event > TERM_MOUSE_LOCATOR || t->mouse_form > TERM_MOUSE_FORM_PIXELS ||
        t->locator.events > (TERM_LOCATOR_DOWN | TERM_LOCATOR_UP) ||
        t->csi_param_count > TERM_CSI_PARAM_MAX_LEN ||
        t->osc_len > TERM_OSC_SPEC_MAX + 1 || t->osc_asks > TERM_OSC_ASK_MAX)
        return sst_refuse(c, "the terminal's parser out of range");
    for (int i = 0; i < TERM_OSC_ASK_MAX; i++)
        if (t->osc_ask[i].which >= VTERM_COLORS)
            return sst_refuse(c, "an OSC answer for no color");
    return true;
}
