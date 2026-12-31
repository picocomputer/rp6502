/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * The themes of the debugger: the colors of Dear ImGui's widgets, and the
 * colors the debugger's windows choose for their own meanings, which have a
 * value in each theme.
 */

#ifndef _HOST_SOKOL_DBG_LOOK_H_
#define _HOST_SOKOL_DBG_LOOK_H_

#include "imgui.h"

/* The themes, in the order of Options > Theme. */
enum
{
    LOOK_RP6_DARK,
    LOOK_RP6_LIGHT,
    LOOK_DARK,
    LOOK_LIGHT,
    LOOK_CLASSIC,
    LOOK_THEMES
};

/* The colors of the debugger's own. */
enum
{
    LOOK_DIM_TEXT,          /* what is not known, not loaded or not there */
    LOOK_ERROR_TEXT,        /* why something asked for was not done */
    LOOK_SOURCE_TEXT,       /* a line of source among the instructions */
    LOOK_CHANGED,           /* a value for a second after it changed */
    LOOK_STOP_ARROW,        /* the arrow at the instruction the program stopped at */
    LOOK_STOP_ROW,          /* behind that row */
    LOOK_SELECTED,          /* behind the rows of what is chosen */
    LOOK_SELECTED_BYTE,     /* behind a chosen byte that is in no segment */
    LOOK_BREAKPOINT,        /* the dot of a breakpoint, and its ring under the pointer */
    LOOK_BREAKPOINT_OFF,    /* of one that is switched off */
    LOOK_EDITOR_BREAKPOINT, /* of one the editor set */
    LOOK_BAR_EMPTY,         /* a bar of memory where nothing is */
    LOOK_COLORS
};

/* How much of a segment's color shows, 0 to 1. */
enum
{
    LOOK_TINT,        /* behind its bytes */
    LOOK_TINT_CHOSEN, /* behind its bytes that are chosen */
    LOOK_BAR,         /* its bar and its square */
    LOOK_BAR_CHOSEN,  /* those when what is chosen is in it */
    LOOK_STRENGTHS
};

const char *look_theme_name(int theme);

/* Makes a theme the style's colors and the debugger's own. */
void look_apply(int theme);

/* A color of the debugger's own in the theme that was applied: for a draw
 * list, with the style's alpha, and for ImGui::TextColored and PushStyleColor,
 * which apply that alpha themselves. */
ImU32 look(int color);
const ImVec4 &look_vec4(int color);

float look_strength(int strength);

#endif /* _HOST_SOKOL_DBG_LOOK_H_ */
