/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * core/hid/ps2.c against what MiSTer's Main sends a core: every row of
 * Main_MiSTer input.cpp's ev2ps2 (scan code set 2) that is a key, with the
 * HID usage of the Linux key it is (Linux's hid-input.c, read the other
 * way). Print Screen and Pause are the E0 7C and E0 77 hps_io makes of
 * the longer sequences Main sends for them.
 */

#include "core/hid/ps2.h"

#include "utest.h"

#include <stdbool.h>
#include <stdint.h>

#define E0 PS2_E0

static const struct
{
    const char *key;
    uint16_t code;
    uint8_t usage;
} ps2_main[] = {
    {"ESC", 0x76, 0x29},
    {"1", 0x16, 0x1E},
    {"2", 0x1E, 0x1F},
    {"3", 0x26, 0x20},
    {"4", 0x25, 0x21},
    {"5", 0x2E, 0x22},
    {"6", 0x36, 0x23},
    {"7", 0x3D, 0x24},
    {"8", 0x3E, 0x25},
    {"9", 0x46, 0x26},
    {"0", 0x45, 0x27},
    {"MINUS", 0x4E, 0x2D},
    {"EQUAL", 0x55, 0x2E},
    {"BACKSPACE", 0x66, 0x2A},
    {"TAB", 0x0D, 0x2B},
    {"Q", 0x15, 0x14},
    {"W", 0x1D, 0x1A},
    {"E", 0x24, 0x08},
    {"R", 0x2D, 0x15},
    {"T", 0x2C, 0x17},
    {"Y", 0x35, 0x1C},
    {"U", 0x3C, 0x18},
    {"I", 0x43, 0x0C},
    {"O", 0x44, 0x12},
    {"P", 0x4D, 0x13},
    {"LEFTBRACE", 0x54, 0x2F},
    {"RIGHTBRACE", 0x5B, 0x30},
    {"ENTER", 0x5A, 0x28},
    {"LEFTCTRL", 0x14, 0xE0},
    {"A", 0x1C, 0x04},
    {"S", 0x1B, 0x16},
    {"D", 0x23, 0x07},
    {"F", 0x2B, 0x09},
    {"G", 0x34, 0x0A},
    {"H", 0x33, 0x0B},
    {"J", 0x3B, 0x0D},
    {"K", 0x42, 0x0E},
    {"L", 0x4B, 0x0F},
    {"SEMICOLON", 0x4C, 0x33},
    {"APOSTROPHE", 0x52, 0x34},
    {"GRAVE", 0x0E, 0x35},
    {"LEFTSHIFT", 0x12, 0xE1},
    {"BACKSLASH", 0x5D, 0x31},
    {"Z", 0x1A, 0x1D},
    {"X", 0x22, 0x1B},
    {"C", 0x21, 0x06},
    {"V", 0x2A, 0x19},
    {"B", 0x32, 0x05},
    {"N", 0x31, 0x11},
    {"M", 0x3A, 0x10},
    {"COMMA", 0x41, 0x36},
    {"DOT", 0x49, 0x37},
    {"SLASH", 0x4A, 0x38},
    {"RIGHTSHIFT", 0x59, 0xE5},
    {"KPASTERISK", 0x7C, 0x55},
    {"LEFTALT", 0x11, 0xE2},
    {"SPACE", 0x29, 0x2C},
    {"CAPSLOCK", 0x58, 0x39},
    {"F1", 0x05, 0x3A},
    {"F2", 0x06, 0x3B},
    {"F3", 0x04, 0x3C},
    {"F4", 0x0C, 0x3D},
    {"F5", 0x03, 0x3E},
    {"F6", 0x0B, 0x3F},
    {"F7", 0x83, 0x40},
    {"F8", 0x0A, 0x41},
    {"F9", 0x01, 0x42},
    {"F10", 0x09, 0x43},
    /* Main keeps these two for its joystick and mouse emulation and sends
     * them only to a core that asks for its keyboard's commands (PS2WE),
     * but they are keys. */
    {"NUMLOCK", 0x77, 0x53},
    {"SCROLLLOCK", 0x7E, 0x47},
    {"KP7", 0x6C, 0x5F},
    {"KP8", 0x75, 0x60},
    {"KP9", 0x7D, 0x61},
    {"KPMINUS", 0x7B, 0x56},
    {"KP4", 0x6B, 0x5C},
    {"KP5", 0x73, 0x5D},
    {"KP6", 0x74, 0x5E},
    {"KPPLUS", 0x79, 0x57},
    {"KP1", 0x69, 0x59},
    {"KP2", 0x72, 0x5A},
    {"KP3", 0x7A, 0x5B},
    {"KP0", 0x70, 0x62},
    {"KPDOT", 0x71, 0x63},
    /* Main sends Zenkaku/Hankaku as the grave key, which a Japanese PS/2
     * board has there. */
    {"ZENKAKUHANKAKU", 0x0E, 0x35},
    {"102ND", 0x61, 0x64},
    {"F11", 0x78, 0x44},
    {"F12", 0x07, 0x45},
    {"RO", 0x51, 0x87},
    {"KATAKANA", 0x13, 0x88},
    {"HIRAGANA", 0x13, 0x88},
    {"HENKAN", 0x64, 0x8A},
    {"KATAKANAHIRAGANA", 0x13, 0x88},
    {"MUHENKAN", 0x67, 0x8B},
    {"KPENTER", E0 | 0x5A, 0x58},
    {"RIGHTCTRL", E0 | 0x14, 0xE4},
    {"KPSLASH", E0 | 0x4A, 0x54},
    {"SYSRQ", E0 | 0x7C, 0x46},
    {"RIGHTALT", E0 | 0x11, 0xE6},
    {"HOME", E0 | 0x6C, 0x4A},
    {"UP", E0 | 0x75, 0x52},
    {"PAGEUP", E0 | 0x7D, 0x4B},
    {"LEFT", E0 | 0x6B, 0x50},
    {"RIGHT", E0 | 0x74, 0x4F},
    {"END", E0 | 0x69, 0x4D},
    {"DOWN", E0 | 0x72, 0x51},
    {"PAGEDOWN", E0 | 0x7A, 0x4E},
    {"INSERT", E0 | 0x70, 0x49},
    {"DELETE", E0 | 0x71, 0x4C},
    {"PAUSE", E0 | 0x77, 0x48},
    {"YEN", 0x6A, 0x89},
    {"LEFTMETA", E0 | 0x1F, 0xE3},
    {"RIGHTMETA", E0 | 0x27, 0xE7},
    {"COMPOSE", E0 | 0x2F, 0x65},
    /* Key 194, a German board's U umlaut as Main has it. */
    {"194", 0x5D, 0x31},
};

#define PS2_MAIN_N (sizeof ps2_main / sizeof ps2_main[0])

UTEST(ps2, every_key_main_sends_is_its_usage)
{
    for (size_t i = 0; i < PS2_MAIN_N; i++)
    {
        uint8_t got = ps2_set2_usage(ps2_main[i].code);
        if (got != ps2_main[i].usage)
            fprintf(stderr, "KEY_%s: 0x%03X gives 0x%02X, not 0x%02X\n",
                    ps2_main[i].key, ps2_main[i].code, got, ps2_main[i].usage);
        EXPECT_EQ(got, ps2_main[i].usage);
    }
}

/* Every code the table has a key for is one Main sends, so the table
 * holds nothing Main cannot reach, and every other code is no key: the
 * F17 to F20 Main keeps for its emulation modes among them (codes 1 to 4,
 * never sent), E0 12, the fake shift inside Print Screen's sequence, and
 * the codes past 83. */
UTEST(ps2, only_what_main_sends_is_a_key)
{
    for (uint16_t code = 0; code < 0x200; code++)
    {
        bool sent = false;
        for (size_t i = 0; i < PS2_MAIN_N; i++)
            sent |= ps2_main[i].code == code;
        if (!sent && ps2_set2_usage(code))
            fprintf(stderr, "0x%03X is a key Main never sends\n", code);
        EXPECT_EQ(sent, ps2_set2_usage(code) != 0);
    }
    EXPECT_EQ(ps2_set2_usage(E0 | 0x12), 0);
    EXPECT_EQ(ps2_set2_usage(0x02), 0);
    EXPECT_EQ(ps2_set2_usage(0xF0), 0);
}

UTEST_MAIN();
