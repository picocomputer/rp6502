/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * sw/hps.c through mmio.h's seam: the registers of mister_core's host
 * window (sw/bridge.h) as hps_io fills them, read by hps_task into the
 * real HID drivers, checked in their XRAM blocks and in what the keyboard
 * types.
 */

#include "core/hid/hid.h"
#include "core/hid/keyboard.h"
#include "core/hid/keymap.h"
#include "core/hid/layout.h"
#include "core/hid/ps2.h"
#include "core/hid/usage.h"
#include "core/hid/mouse.h"
#include "core/hid/gamepad.h"
#include "core/hid/tablet.h"
#include "core/hid/typed.h"
#include "core/sys/config.h"
#include "core/sys/event.h"
#include "core/sys/xram.h"
#include "core/term/vterm.h"

#include "sw/bridge.h"
#include "sw/hps.h"
#include "mmio_test.h"

#include "utest.h"

#include <string.h>

#define AT_PAD 0x1000
#define AT_KEYBOARD 0x2000
#define AT_MOUSE 0x3000

/* The byte offsets of gamepad_xram_t's fields, private to gamepad.c. */
#define GAMEPAD_DPAD 0
#define GAMEPAD_STICKS 1
#define GAMEPAD_BUTTON0 2
#define GAMEPAD_BUTTON1 3
#define GAMEPAD_LX 4
#define GAMEPAD_LY 5
#define GAMEPAD_RX 6
#define GAMEPAD_RY 7
#define GAMEPAD_LT 8
#define GAMEPAD_RT 9

extern uint64_t hid_host_ns;
extern int hid_host_chords;

/* sw/ss.c's, which the savestate hotkeys call: each call, slot and save,
 * in the order made. */
static int ss_keys;
static uint32_t ss_key_slot;
static bool ss_key_save;

void ss_key(uint32_t slot, bool save)
{
    ss_keys++;
    ss_key_slot = slot;
    ss_key_save = save;
}

/* hps_io's keyboard, 16 keys queued as PS2_KEY reads them. */
static uint32_t a_ps2_key, a_mouse_xy, a_mouse_wb, a_joy[JOY_PLAYERS][3];
static uint32_t ps2_queue[16];
static unsigned ps2_head, ps2_tail;

static uint32_t ps2_pop(uint32_t addr)
{
    (void)addr;
    if (ps2_head == ps2_tail)
        return 0;
    return ps2_queue[ps2_tail++ % 16];
}

static const uint8_t *gamepad_rec(int player)
{
    return (uint8_t *)&xram[AT_PAD + player * 10];
}

static bool key_down(uint8_t usage)
{
    return xram[AT_KEYBOARD + (usage >> 3)] >> (usage & 7) & 1;
}

/* A fresh firmware's input, with the mouse's sums at 0 and nothing from
 * Main yet, and the layouts given. */
static void start(const char *layouts)
{
    mmio_test_reset();
    a_ps2_key = MMIO_TEST_ADDR(PS2_KEY);
    a_mouse_xy = MMIO_TEST_ADDR(PS2_MOUSE_XY);
    a_mouse_wb = MMIO_TEST_ADDR(PS2_MOUSE_WB);
    for (int n = 0; n < JOY_PLAYERS; n++)
    {
        a_joy[n][0] = MMIO_TEST_ADDR(JOY_BUTTONS(n));
        a_joy[n][1] = MMIO_TEST_ADDR(JOY_STICKS(n));
        a_joy[n][2] = MMIO_TEST_ADDR(JOY_TRIG(n));
    }
    mmio_test_reg(a_ps2_key, ps2_pop, NULL);
    ps2_head = ps2_tail = 0;
    ss_keys = 0;
    for (int slot = 0; slot < HID_MAX_SLOTS; slot++)
        hid_umount(slot);
    event_pads_reset();
    keyboard_init();
    keymap_init();
    mouse_init();
    gamepad_init();
    tablet_init();
    keymap_abandon();
    hid_host_ns = 0;
    layout_set_list(layouts);
    memset((uint8_t *)xram, 0, 0x10000);
    keyboard_xreg(AT_KEYBOARD);
    mouse_xreg(AT_MOUSE);
    gamepad_xreg(AT_PAD);
    hps_init();
}

/* A key in set 2, with PS2_E0, down or up, as hps_io queues it. */
static void key(uint16_t code, bool down)
{
    ps2_queue[ps2_head++ % 16] = PS2_KEY_VALID | (down ? PS2_KEY_DOWN : 0) | code;
    hps_task();
}

static void tap(uint16_t code)
{
    key(code, true);
    key(code, false);
}

static size_t typed(char *buf, size_t max)
{
    return typed_read(buf, max);
}

/* The mouse's sums as hps_io keeps them. */
static void hps_mouse(uint32_t xy, uint32_t wb)
{
    mmio_test_set(a_mouse_xy, xy);
    mmio_test_set(a_mouse_wb, wb);
    hps_task();
}

static bool mouse_mounted(void)
{
    for (int slot = 0; slot < HID_MAX_SLOTS; slot++)
        if (hid_slot_claims(slot) & HID_CLAIM_MOUSE)
            return true;
    return false;
}

/* The joysticks' registers, JOY_BUTTONS, JOY_STICKS and JOY_TRIG each. */
static void hps_pads_tell(const uint32_t regs[JOY_PLAYERS][3])
{
    for (int n = 0; n < JOY_PLAYERS; n++)
        for (int r = 0; r < 3; r++)
            mmio_test_set(a_joy[n][r], regs[n][r]);
    hps_task();
}

UTEST(hps, a_key_goes_down_and_up_in_the_bitmap)
{
    start("US");
    ASSERT_EQ(xram[AT_KEYBOARD] & 1, 1); /* no key down */

    key(0x1C, true); /* A */
    ASSERT_TRUE(key_down(HID_KEY_A));
    ASSERT_EQ(xram[AT_KEYBOARD] & 1, 0);

    key(0x1C, false);
    ASSERT_FALSE(key_down(HID_KEY_A));
    ASSERT_EQ(xram[AT_KEYBOARD] & 1, 1);
}

/* E0 74 is the right arrow and 74 alone the keypad's 6. */
UTEST(hps, an_e0_key_is_not_its_plain_code)
{
    start("US");
    key(PS2_E0 | 0x74, true);
    ASSERT_TRUE(key_down(HID_KEY_ARROW_RIGHT));
    ASSERT_FALSE(key_down(HID_KEY_KEYPAD_6));
    key(0x74, true);
    ASSERT_TRUE(key_down(HID_KEY_KEYPAD_6));
    key(PS2_E0 | 0x74, false);
    ASSERT_FALSE(key_down(HID_KEY_ARROW_RIGHT));
    ASSERT_TRUE(key_down(HID_KEY_KEYPAD_6));
    key(0x74, false);
    ASSERT_EQ(xram[AT_KEYBOARD] & 1, 1);

    /* The right GUI and Ctrl are the E0 forms of nothing and left Ctrl. */
    key(PS2_E0 | 0x14, true);
    ASSERT_TRUE(key_down(0xE4));
    ASSERT_FALSE(key_down(0xE0));
    key(PS2_E0 | 0x14, false);
}

UTEST(hps, keys_type_through_the_layout)
{
    start("US");
    char buf[16];
    tap(0x1C); /* a */
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    ASSERT_EQ(buf[0], 'a');

    key(0x12, true); /* left Shift */
    tap(0x1C);
    key(0x12, false);
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    ASSERT_EQ(buf[0], 'A');

    tap(0x5A); /* Enter */
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    ASSERT_EQ(buf[0], '\r');

    /* 1A is the key a US board has Z on, and a German one Y. */
    layout_set_list("DE");
    tap(0x1A);
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    ASSERT_EQ(buf[0], 'y');
}

/* F12 is a key a program has, with the OSD on Win+F12, and the E0 keys
 * send their sequences. */
UTEST(hps, f12_and_the_e0_keys_send_their_sequences)
{
    start("US");
    char buf[16];
    tap(0x07);
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)5);
    ASSERT_EQ(memcmp(buf, "\x1B[24~", 5), 0);

    tap(PS2_E0 | 0x75); /* up */
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)3);
    ASSERT_EQ(memcmp(buf, "\x1B[A", 3), 0);

    tap(PS2_E0 | 0x71); /* Delete */
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)4);
    ASSERT_EQ(memcmp(buf, "\x1B[3~", 4), 0);

    tap(PS2_E0 | 0x4A); /* keypad / */
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    ASSERT_EQ(buf[0], '/');
}

/* hps_io gives Pause a key down and no key up, so it comes up at once,
 * and a code that is no key changes nothing. */
UTEST(hps, pause_comes_up_by_itself)
{
    start("US");
    key(PS2_E0 | 0x77, true);
    ASSERT_FALSE(key_down(HID_KEY_PAUSE));
    ASSERT_EQ(xram[AT_KEYBOARD] & 1, 1);

    key(0x02, true);
    key(PS2_E0 | 0x12, true);
    ASSERT_EQ(xram[AT_KEYBOARD] & 1, 1);
}

/* Main sends no repeats: a held key repeats by core/hid's clock, after
 * half a second and then every 30 ms, until it goes up or another key
 * goes down, Shift included. A key with a sequence repeats it whole.
 * keymap.c's rules, here because this harness has the clock test_keymap's
 * machine has not got. */
UTEST(hps, a_held_key_repeats_until_it_goes_up)
{
    start("US");
    char buf[8];
    key(0x1C, true); /* a */
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    hid_host_ns += 499 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)0);
    hid_host_ns += 1000000ull;
    keymap_task();
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    ASSERT_EQ(buf[0], 'a');
    hid_host_ns += 30 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);

    key(0x12, true); /* left Shift */
    typed(buf, sizeof buf);
    hid_host_ns += 1000 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)0);
    key(0x12, false);
    key(0x1C, false);

    key(PS2_E0 | 0x75, true); /* up */
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)3);
    hid_host_ns += 500 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)3);
    ASSERT_EQ(memcmp(buf, "\x1B[A", 3), 0);
    key(PS2_E0 | 0x75, false);
    hid_host_ns += 1000 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)0);
}

/* DECARM off: the first press is typed and nothing follows it, and
 * turning it back on does not start a key already held. Turned off while
 * a key repeats, the repeat ends. */
UTEST(hps, nothing_repeats_with_autorepeat_off)
{
    start("US");
    char buf[8];
    vterm.autorepeat = false;
    key(0x1C, true);
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    hid_host_ns += 1000 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)0);
    vterm.autorepeat = true;
    hid_host_ns += 1000 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)0);
    key(0x1C, false);

    key(PS2_E0 | 0x75, true);
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)3);
    hid_host_ns += 500 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)3);
    vterm.autorepeat = false;
    hid_host_ns += 30 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)0);
    vterm.autorepeat = true;
    key(PS2_E0 | 0x75, false);
}

/* A lock key, GUI-Space and Ctrl-Alt-Delete each act once however long
 * they are held, and Ctrl-Alt-Delete takes the keypad's Delete too,
 * wherever NumLock is. */
UTEST(hps, lock_keys_and_chords_act_once)
{
    start("US DE");
    hid_host_chords = 0;
    char buf[8];
    key(0x58, true); /* CapsLock */
    hid_host_ns += 1000 * 1000000ull;
    keymap_task();
    ASSERT_EQ(xram[AT_KEYBOARD] & 4, 4);
    key(0x58, false);
    tap(0x1C);
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    ASSERT_EQ(buf[0], 'A');

    /* GUI-Space goes to the next layout of the list, where the key in
     * US's Y place, 0x35, types z. */
    key(PS2_E0 | 0x1F, true);
    key(0x29, true);
    hid_host_ns += 1000 * 1000000ull;
    keymap_task();
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)0);
    key(0x29, false);
    key(PS2_E0 | 0x1F, false);
    tap(0x35);
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)1);
    ASSERT_EQ(buf[0], 'Z');

    key(0x14, true); /* left Ctrl */
    key(0x11, true); /* left Alt */
    key(PS2_E0 | 0x71, true); /* Delete */
    hid_host_ns += 1000 * 1000000ull;
    keymap_task();
    ASSERT_EQ(hid_host_chords, 1);
    key(PS2_E0 | 0x71, false);
    tap(0x71); /* the keypad's Delete, NumLock on */
    ASSERT_EQ(hid_host_chords, 2);
    key(0x11, false);
    key(0x14, false);
    tap(0x77); /* NumLock */
    key(0x14, true);
    key(0x11, true);
    tap(0x71);
    ASSERT_EQ(hid_host_chords, 3);
    key(0x11, false);
    key(0x14, false);
    ASSERT_EQ(typed(buf, sizeof buf), (size_t)0);
}

/* The sums' movement since the last read, at half a count a block unit as
 * every USB mouse is, Y and the wheel turned to HID's way. The mouse is
 * mounted by the first thing it sends, and not before. */
UTEST(hps, the_mouse_moves_and_clicks)
{
    start("US");
    uint8_t x0 = xram[AT_MOUSE + 1], y0 = xram[AT_MOUSE + 2];
    hps_mouse(0, 0);
    ASSERT_FALSE(mouse_mounted());

    /* Right 0x40 and up 0x20, PS/2's Y. */
    hps_mouse(0x00200040u, 0);
    ASSERT_TRUE(mouse_mounted());
    ASSERT_EQ(xram[AT_MOUSE + 1], (uint8_t)(x0 + 0x20));
    ASSERT_EQ(xram[AT_MOUSE + 2], (uint8_t)(y0 - 0x10));
    ASSERT_EQ(xram[AT_MOUSE + 0], 0);

    /* Left and middle down, then the sums back where they were: the
     * movement wraps through 0. */
    hps_mouse(0x00200040u, 0x05u);
    ASSERT_EQ(xram[AT_MOUSE + 0], 0x05);
    hps_mouse(0xFFF0FFC0u, 0x05u);
    ASSERT_EQ(xram[AT_MOUSE + 1], (uint8_t)(x0 + 0x20 - 0x40));
    ASSERT_EQ(xram[AT_MOUSE + 2], (uint8_t)(y0 - 0x10 + 0x18));

    /* The fourth and fifth buttons, back and forward. */
    hps_mouse(0xFFF0FFC0u, 0x18u);
    ASSERT_EQ(xram[AT_MOUSE + 0], 0x18);

    /* Two notches of the wheel away from the user are -2 to PS/2 and +2
     * to HID. */
    uint8_t w0 = xram[AT_MOUSE + 3];
    hps_mouse(0xFFF0FFC0u, 0xFFFE0000u);
    ASSERT_EQ(xram[AT_MOUSE + 3], (uint8_t)(w0 + 2));
    ASSERT_EQ(xram[AT_MOUSE + 0], 0);
    ASSERT_EQ(xram[AT_MOUSE + 4], 0); /* no pan */
}

static void pads(uint32_t joy, uint32_t sticks, uint32_t trig)
{
    uint32_t regs[JOY_PLAYERS][3] = {{0}};
    regs[0][0] = joy;
    regs[0][1] = sticks;
    regs[0][2] = trig;
    hps_pads_tell(regs);
}

/* A player is no controller until Main has sent something for it, and is
 * one from then on, of no type the core can know: Main has its buttons at
 * the SNES's positions, whatever the controller's labels say. */
UTEST(hps, a_joystick_is_a_player_once_it_is_heard)
{
    start("US");
    pads(0, 0, 0);
    for (int i = 0; i < 10; i++)
        ASSERT_EQ(gamepad_rec(0)[i], 0);

    pads(1u << 3, 0, 0); /* up */
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_DPAD],
              0x80 | (GAMEPAD_TYPE_UNKNOWN << 4) | 0x01);
    pads(0, 0, 0);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_DPAD], 0x80 | (GAMEPAD_TYPE_UNKNOWN << 4));
    for (int player = 1; player < 4; player++)
        ASSERT_EQ(gamepad_rec(player)[GAMEPAD_DPAD], 0);
}

UTEST(hps, a_joystick_reaches_the_gamepad_record)
{
    start("US");
    static const struct
    {
        uint32_t joy;
        uint8_t dpad;
    } dirs[] = {
        {1u << 0, 0x8}, {1u << 1, 0x4}, {1u << 2, 0x2}, {1u << 3, 0x1},
    };
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++)
    {
        pads(dirs[i].joy, 0, 0);
        ASSERT_EQ(gamepad_rec(0)[GAMEPAD_DPAD] & 0x0F, dirs[i].dpad);
        ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON0], 0);
        ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON1], 0);
    }

    /* CONF_STR's J buttons from bit 4: A, B, X, Y, L, R, Select, Start,
     * L2, R2, L3, R3. */
    static const struct
    {
        int bit, byte;
        uint8_t mask;
    } buttons[] = {
        {4, GAMEPAD_BUTTON0, 1u << 0},  /* A */
        {5, GAMEPAD_BUTTON0, 1u << 1},  /* B */
        {6, GAMEPAD_BUTTON0, 1u << 3},  /* X */
        {7, GAMEPAD_BUTTON0, 1u << 4},  /* Y */
        {8, GAMEPAD_BUTTON0, 1u << 6},  /* L1 */
        {9, GAMEPAD_BUTTON0, 1u << 7},  /* R1 */
        {10, GAMEPAD_BUTTON1, 1u << 2}, /* Select */
        {11, GAMEPAD_BUTTON1, 1u << 3}, /* Start */
        {14, GAMEPAD_BUTTON1, 1u << 5}, /* L3 */
        {15, GAMEPAD_BUTTON1, 1u << 6}, /* R3 */
    };
    for (size_t i = 0; i < sizeof buttons / sizeof buttons[0]; i++)
    {
        pads(1u << buttons[i].bit, 0, 0);
        int other = buttons[i].byte == GAMEPAD_BUTTON0 ? GAMEPAD_BUTTON1 : GAMEPAD_BUTTON0;
        ASSERT_EQ(gamepad_rec(0)[buttons[i].byte], buttons[i].mask);
        ASSERT_EQ(gamepad_rec(0)[other], 0);
        ASSERT_EQ(gamepad_rec(0)[GAMEPAD_DPAD] & 0x0F, 0);
    }

    /* L2 and R2 as buttons are their triggers at full scale. */
    pads(1u << 12, 0, 0);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON1], 0x01);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_LT], 255);
    pads(1u << 13, 0, 0);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON1], 0x02);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_RT], 255);

    /* The sticks, {right, left} each {Y, X}, and the triggers. */
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_DPAD] & GAMEPAD_FEAT_STICKS, 0);
    pads(0, 0x40C0817Fu, 0x80C0);
    ASSERT_EQ((int8_t)gamepad_rec(0)[GAMEPAD_LX], 127);
    ASSERT_EQ((int8_t)gamepad_rec(0)[GAMEPAD_LY], -127);
    ASSERT_EQ((int8_t)gamepad_rec(0)[GAMEPAD_RX], -64);
    ASSERT_EQ((int8_t)gamepad_rec(0)[GAMEPAD_RY], 64);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_LT], 0xC0);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_RT], 0x80);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_STICKS] & 0x0F, 0x09); /* up, right */
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON1], 0x03);
    /* A right stick that has moved says the controller has two. */
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_DPAD] & GAMEPAD_FEAT_STICKS, GAMEPAD_FEAT_STICKS);
}

UTEST(hps, four_joysticks_are_four_players)
{
    start("US");
    uint32_t regs[JOY_PLAYERS][3] = {{0}};
    for (int player = 0; player < 4; player++)
        regs[player][0] = 1u << (4 + player);
    hps_pads_tell(regs);
    static const uint8_t want[4] = {1u << 0, 1u << 1, 1u << 3, 1u << 4};
    for (int player = 0; player < 4; player++)
    {
        ASSERT_EQ(gamepad_rec(player)[GAMEPAD_DPAD] & 0x80, 0x80);
        ASSERT_EQ(gamepad_rec(player)[GAMEPAD_BUTTON0], want[player]);
    }
}

/* Mapping the gamepads' block blanks it, and hps_refresh, which sw/hid.c's
 * hid_remapped calls, has the players told again. */
UTEST(hps, mapping_the_block_tells_the_players_again)
{
    start("US");
    pads(1u << 11, 0x0000007Fu, 0); /* Start, the left stick right */
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON1], 1u << 3);
    gamepad_xreg(AT_PAD);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON1], 0);
    pads(1u << 11, 0x0000007Fu, 0);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON1], 0);
    hps_refresh();
    pads(1u << 11, 0x0000007Fu, 0);
    ASSERT_EQ(gamepad_rec(0)[GAMEPAD_BUTTON1], 1u << 3);
    ASSERT_EQ((int8_t)gamepad_rec(0)[GAMEPAD_LX], 127);
}

/* F1 to F4 are the program's, with Alt held or not; with either Win key
 * held, an F key going down is taken for a savestate hotkey, a load of its
 * slot, or a save with Alt as well, and never reaches the program, though
 * Win and Alt do. catches: an F key taken as a hotkey without Win. */
UTEST(hps, f1_is_the_programs_unless_win_is_held)
{
    start("US");
    key(0x05, true); /* F1 */
    ASSERT_TRUE(key_down(HID_KEY_F1));
    key(0x05, false);
    key(0x11, true); /* left Alt */
    key(0x05, true);
    ASSERT_TRUE(key_down(HID_KEY_F1));
    ASSERT_TRUE(key_down(HID_KEY_ALT_LEFT));
    key(0x05, false);
    key(0x11, false);
    ASSERT_EQ(ss_keys, 0);

    key(PS2_E0 | 0x1F, true); /* left Win */
    ASSERT_TRUE(key_down(0xE3)); /* left GUI */
    key(0x05, true);
    ASSERT_EQ(ss_keys, 1);
    ASSERT_EQ(ss_key_slot, 0u);
    ASSERT_FALSE(ss_key_save);
    ASSERT_FALSE(key_down(HID_KEY_F1));
    key(0x11, true);
    key(0x04, true); /* F3 */
    ASSERT_EQ(ss_keys, 2);
    ASSERT_EQ(ss_key_slot, 2u);
    ASSERT_TRUE(ss_key_save);
    ASSERT_FALSE(key_down(HID_KEY_F3));
    key(PS2_E0 | 0x1F, false);
    key(0x05, false);
    key(0x04, false);
    key(0x11, false);
    ASSERT_EQ(xram[AT_KEYBOARD] & 1, 1);
}

UTEST_MAIN();
