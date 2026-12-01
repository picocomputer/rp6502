/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The title screen the console shows on a first boot: the
 * machine's name in double size, its version, the docs' address and the
 * keys of the MiSTer's manual in a box, centered on the terminal's 80
 * columns by 30 rows, 640 by 480 in 8 by 16 cells. */

#include "welcome.h"
#include "core/com/com.h"
#include "core/sys/sst.h"
#include "core/sys/version.h"
#include "bridge.h"

#include <stdbool.h>
#include <string.h>

/* The colours, the coat and the horns of the docs' Highland cow. Make
 * both "" for black and white. */
#define WELCOME_TITLE "\33[38;2;208;167;121m"
#define WELCOME_BOX "\33[38;2;203;133;70m"

/* A run of the box's border in DEC Special Graphics, G1, shifted in with
 * SO and out with SI, in its colour. */
#define WELCOME_LINE(s) WELCOME_BOX "\16" s "\17\33[m"
#define WELCOME_EDGE WELCOME_LINE("x")

/* The box is 45 columns, from column 17: two spaces each side of the
 * widest key row, 39 columns. */
#define WELCOME_HORIZ "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq"

/* Eleven rows, from row 10: the title's two, a blank, the version, the
 * address, a blank and the box's five. The title's double-width line
 * has 40 columns, and 11 spaces put its 17 as near the middle as double
 * width allows, at columns 23 to 56. The rest is centered under the
 * title rather than on the screen, a column to the left. The version's
 * column is the one thing worked out as it prints. The cursor is hidden,
 * and left at row 22, below the box. */
static const char welcome[] =
    "\33[H\33[2J\33[?25l\33)0"
    "\33[10;1H\33#3           " WELCOME_TITLE RP6502_NAME "\33[m"
    "\33[11;1H\33#4           " WELCOME_TITLE RP6502_NAME "\33[m"
    "\33[13;%uH%s"
    "\33[14;24Hhttps://picocomputer.github.io/"
    "\33[16;17H" WELCOME_LINE("l" WELCOME_HORIZ "k")
    "\33[17;17H" WELCOME_EDGE "  Win+F12              Menu and Load ROM   " WELCOME_EDGE
    "\33[18;17H" WELCOME_EDGE "  Win+F1 to F4         Load savestate 1-4  " WELCOME_EDGE
    "\33[19;17H" WELCOME_EDGE "  Win+Alt+F1 to F4     Save savestate 1-4  " WELCOME_EDGE
    "\33[20;17H" WELCOME_LINE("m" WELCOME_HORIZ "j")
    "\33)B\33[22;1H";

/* The first pass of the main loop has decided, a program has run, and
 * the title screen is up. */
static bool welcome_decided;
static bool welcome_ran;
static bool welcome_shown;

#define WELCOME_SST(X)                                                       \
    X(SKIP, welcome_decided, "the title screen, decided once at boot")       \
    X(SKIP, welcome_ran, "the title screen, decided once at boot")           \
    X(SKIP, welcome_shown, "the title screen, before any program ran")
SST_TABLE(welcome, WELCOME_SST)

/* The first pass of the main loop draws the title screen only when no
 * program has run and the slot holds no ROM: a first boot. A boot with a
 * ROM, as after an OSD reset, leaves the terminal clear for it. */
void welcome_task(void)
{
    if (welcome_decided)
        return;
    welcome_decided = true;
    if (welcome_ran || ROM_LOADED)
        return;
    const char *version = version_string();
    size_t len = strlen(version);
    com_printf(welcome, len < 78 ? (unsigned)(80 - len) / 2 : 1u, version);
    welcome_shown = true;
}

/* The first program after the title screen starts on a reset terminal:
 * RIS clears the screen and gives back the cursor and the character sets. */
void welcome_run(void)
{
    welcome_ran = true;
    if (!welcome_shown)
        return;
    welcome_shown = false;
    com_printf("\33c");
}
