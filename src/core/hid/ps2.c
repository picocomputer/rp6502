/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* PS/2 scan code set 2 to HID usages, the pairs of Microsoft's "USB HID to
 * PS/2 Scan Code Translation Table". It covers every code MiSTer's Main
 * sends a core (input.cpp's ev2ps2) and the rest of a 104-key keyboard's.
 *
 * 5D is the key beside Enter on both ANSI and ISO boards, HID's 31 and 32,
 * which Linux, and so Main, already reads as one key. It is 31 here, the
 * usage every layout in core/def types. */

#include "core/hid/ps2.h"

#include <stddef.h>

/* The codes without E0, from 00 to 83. */
static const uint8_t ps2_plain[0x84] = {
    [0x01] = 0x42, /* F9 */
    [0x03] = 0x3E, /* F5 */
    [0x04] = 0x3C, /* F3 */
    [0x05] = 0x3A, /* F1 */
    [0x06] = 0x3B, /* F2 */
    [0x07] = 0x45, /* F12 */
    [0x09] = 0x43, /* F10 */
    [0x0A] = 0x41, /* F8 */
    [0x0B] = 0x3F, /* F6 */
    [0x0C] = 0x3D, /* F4 */
    [0x0D] = 0x2B, /* Tab */
    [0x0E] = 0x35, /* ` ~ */
    [0x11] = 0xE2, /* left Alt */
    [0x12] = 0xE1, /* left Shift */
    [0x13] = 0x88, /* International 2, katakana and hiragana */
    [0x14] = 0xE0, /* left Ctrl */
    [0x15] = 0x14, /* Q */
    [0x16] = 0x1E, /* 1 */
    [0x1A] = 0x1D, /* Z */
    [0x1B] = 0x16, /* S */
    [0x1C] = 0x04, /* A */
    [0x1D] = 0x1A, /* W */
    [0x1E] = 0x1F, /* 2 */
    [0x21] = 0x06, /* C */
    [0x22] = 0x1B, /* X */
    [0x23] = 0x07, /* D */
    [0x24] = 0x08, /* E */
    [0x25] = 0x21, /* 4 */
    [0x26] = 0x20, /* 3 */
    [0x29] = 0x2C, /* Space */
    [0x2A] = 0x19, /* V */
    [0x2B] = 0x09, /* F */
    [0x2C] = 0x17, /* T */
    [0x2D] = 0x15, /* R */
    [0x2E] = 0x22, /* 5 */
    [0x31] = 0x11, /* N */
    [0x32] = 0x05, /* B */
    [0x33] = 0x0B, /* H */
    [0x34] = 0x0A, /* G */
    [0x35] = 0x1C, /* Y */
    [0x36] = 0x23, /* 6 */
    [0x3A] = 0x10, /* M */
    [0x3B] = 0x0D, /* J */
    [0x3C] = 0x18, /* U */
    [0x3D] = 0x24, /* 7 */
    [0x3E] = 0x25, /* 8 */
    [0x41] = 0x36, /* , */
    [0x42] = 0x0E, /* K */
    [0x43] = 0x0C, /* I */
    [0x44] = 0x12, /* O */
    [0x45] = 0x27, /* 0 */
    [0x46] = 0x26, /* 9 */
    [0x49] = 0x37, /* . */
    [0x4A] = 0x38, /* / */
    [0x4B] = 0x0F, /* L */
    [0x4C] = 0x33, /* ; */
    [0x4D] = 0x13, /* P */
    [0x4E] = 0x2D, /* - */
    [0x51] = 0x87, /* International 1, ro */
    [0x52] = 0x34, /* ' */
    [0x54] = 0x2F, /* [ */
    [0x55] = 0x2E, /* = */
    [0x58] = 0x39, /* Caps Lock */
    [0x59] = 0xE5, /* right Shift */
    [0x5A] = 0x28, /* Enter */
    [0x5B] = 0x30, /* ] */
    [0x5D] = 0x31, /* \ */
    [0x61] = 0x64, /* the ISO key beside left Shift */
    [0x64] = 0x8A, /* International 4, henkan */
    [0x66] = 0x2A, /* Backspace */
    [0x67] = 0x8B, /* International 5, muhenkan */
    [0x69] = 0x59, /* keypad 1 */
    [0x6A] = 0x89, /* International 3, yen */
    [0x6B] = 0x5C, /* keypad 4 */
    [0x6C] = 0x5F, /* keypad 7 */
    [0x70] = 0x62, /* keypad 0 */
    [0x71] = 0x63, /* keypad . */
    [0x72] = 0x5A, /* keypad 2 */
    [0x73] = 0x5D, /* keypad 5 */
    [0x74] = 0x5E, /* keypad 6 */
    [0x75] = 0x60, /* keypad 8 */
    [0x76] = 0x29, /* Escape */
    [0x77] = 0x53, /* Num Lock */
    [0x78] = 0x44, /* F11 */
    [0x79] = 0x57, /* keypad + */
    [0x7A] = 0x5B, /* keypad 3 */
    [0x7B] = 0x56, /* keypad - */
    [0x7C] = 0x55, /* keypad * */
    [0x7D] = 0x61, /* keypad 9 */
    [0x7E] = 0x47, /* Scroll Lock */
    [0x83] = 0x40, /* F7 */
};

/* The codes after E0, as code and usage. */
static const uint8_t ps2_e0[][2] = {
    {0x11, 0xE6}, /* right Alt */
    {0x14, 0xE4}, /* right Ctrl */
    {0x1F, 0xE3}, /* left GUI */
    {0x27, 0xE7}, /* right GUI */
    {0x2F, 0x65}, /* Application */
    {0x4A, 0x54}, /* keypad / */
    {0x5A, 0x58}, /* keypad Enter */
    {0x69, 0x4D}, /* End */
    {0x6B, 0x50}, /* left */
    {0x6C, 0x4A}, /* Home */
    {0x70, 0x49}, /* Insert */
    {0x71, 0x4C}, /* Delete */
    {0x72, 0x51}, /* down */
    {0x74, 0x4F}, /* right */
    {0x75, 0x52}, /* up */
    {0x77, 0x48}, /* Pause */
    {0x7A, 0x4E}, /* Page Down */
    {0x7C, 0x46}, /* Print Screen */
    {0x7D, 0x4B}, /* Page Up */
};

uint8_t ps2_set2_usage(uint16_t key)
{
    uint8_t code = (uint8_t)key;
    if (!(key & PS2_E0))
        return code < sizeof ps2_plain ? ps2_plain[code] : 0;
    for (size_t i = 0; i < sizeof ps2_e0 / sizeof ps2_e0[0]; i++)
        if (ps2_e0[i][0] == code)
            return ps2_e0[i][1];
    return 0;
}
