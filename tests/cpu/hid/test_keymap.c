/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The keyboard driver of a machine with no system under it, core/hid/keymap.c,
 * as a USB keyboard drives it: boot reports into keyboard_report, and what
 * the keys typed read back from the keyboard's row of the console. These pin
 * what it types today, whatever shape its insides take. */

#include "core/com/com.h"
#include "core/com/manifold.h"
#include "core/com/rln.h"
#include "core/hid/clip.h"
#include "core/hid/hid.h"
#include "core/hid/keyboard.h"
#include "core/hid/keymap.h"
#include "core/hid/layout.h"
#include "core/hid/typed.h"
#include "core/hid/usage.h"
#include "core/str/oem.h"
#include "core/sys/sys.h"
#include "core/term/vterm.h"
#include "host/host.h"
#include "emu_boot.h"
#include <string.h>

/* The clipboard as this machine has it: the host's own, in UTF-8, or the
 * bytes the host keeps for the machine (core/hid/clip.h). The tests' text
 * is ASCII on one line, the same in both. */
static void clipboard_set(const char *text)
{
#if CLIP_CODEPAGE
    host_clipboard_len = (uint16_t)strlen(text);
    memcpy(host_clipboard_bytes, text, host_clipboard_len);
#else
    host_clipboard_set(text);
#endif
}

static const char *clipboard(void)
{
#if CLIP_CODEPAGE
    static char text[CLIP_SIZE + 1];
    memcpy(text, host_clipboard_bytes, host_clipboard_len);
    text[host_clipboard_len] = 0;
    return text;
#else
    return host_clipboard_get();
#endif
}

#define SLOT 3
#define LCTRL KEYBOARD_MODIFIER_LEFTCTRL
#define LSHIFT KEYBOARD_MODIFIER_LEFTSHIFT
#define LALT KEYBOARD_MODIFIER_LEFTALT
#define RALT KEYBOARD_MODIFIER_RIGHTALT
#define LGUI KEYBOARD_MODIFIER_LEFTGUI

/* Keys by their place on a US keyboard, which is what a HID usage names. */
#define KEY_B 0x05
#define KEY_E 0x08
#define KEY_S 0x16
#define KEY_Y 0x1C
#define KEY_1 0x1E
#define KEY_APOSTROPHE 0x34

/* emu_core's machine types through its host's system, so its library has
 * core/hid/hid_null.c, whose keyboard hooks are keymap.c's here. Defining
 * the rest of that file's symbols keeps the linker from pulling it in. */
void hid_remapped(void)
{
}

/* What keymap.c asks of the USB stack: the LEDs, recorded so a test can
 * see them, and whether the boot keyboards are still enumerating, which
 * they are not. */
static int leds_calls;
static uint8_t leds_last;

void hid_set_leds(uint8_t leds)
{
    leds_calls++;
    leds_last = leds;
}

bool hid_boot_enumerating(void)
{
    return false;
}

/* The SET KB setting's storage, which emu_core's config has not got, kept
 * as core/sys/config.c keeps it, so GUI-Space walks a real list. */
static char list_store[LAYOUT_LIST_SIZE];

const char *layout_get_list(void)
{
    return list_store;
}

bool layout_set_list(const char *v)
{
    char checked[LAYOUT_LIST_SIZE];
    if (!layout_check_list(v, checked))
        return false;
    strcpy(list_store, checked);
    layout_apply_list(list_store, true);
    return true;
}

static int layout_named(const char *name)
{
    for (int i = 0; i < layout_count(); i++)
        if (!strcmp(layout_name(i), name))
            return i;
    return -1;
}

/* A boot keyboard: modifier byte, reserved byte, six keycodes. */
static keyboard_connection_t boot_keyboard(void)
{
    keyboard_connection_t desc;
    memset(&desc, 0, sizeof desc);
    desc.valid = true;
    desc.codes_offset = 16;
    desc.codes_count = 6;
    desc.runs[0].bit_pos = 0;
    desc.runs[0].usage_min = HID_KEY_CONTROL_LEFT;
    desc.runs[0].count = 8;
    return desc;
}

/* One report: these modifiers and at most this one key down. */
static void keys(uint8_t modifier, uint8_t keycode)
{
    uint8_t report[8] = {modifier, 0, keycode, 0, 0, 0, 0, 0};
    keyboard_report(SLOT, report, sizeof report);
}

/* A key pressed and let go, with the modifiers held through both. */
static void tap(uint8_t modifier, uint8_t keycode)
{
    keys(modifier, keycode);
    keys(modifier, 0);
}

/* What the keys since the last call typed, as a string. */
static const char *typed(void)
{
    static char buf[64];
    int n = 0, c;
    com_source_t src = COM_SOURCE_KEYBOARD;
    while (n < (int)sizeof buf - 1 && (c = com_getchar(&src)) >= 0)
    {
        buf[n++] = (char)c;
        src = COM_SOURCE_KEYBOARD;
    }
    buf[n] = 0;
    return buf;
}

/* A machine as it boots, with one keyboard plugged in, typing through the
 * named layout of the database. NumLock comes up on, as keymap_init sets
 * it, and the terminal is in its usual modes. */
static void start(const char *layout)
{
    keyboard_umount(SLOT);
    keyboard_init();
    keymap_init();
    keymap_abandon();
    com_rx_clear();
    vterm.app_cursor = false;
    vterm.app_keypad = false;
    vterm.newline_mode = false;
    vterm.vt52 = false;
    keymap_use_layout(layout_named(layout));
    keyboard_connection_t desc = boot_keyboard();
    keyboard_mount(SLOT, &desc, 0, 0);
    keys(0, 0);
    leds_calls = 0;
}

/* The line editor's turn. */
static void line_loop(void)
{
    for (int i = 0; i < 64; i++)
        rln_task();
}

static char line_got[RLN_LINE_MAX];

static void line_read(bool timeout, const char *buf)
{
    (void)timeout;
    strcpy(line_got, buf);
}

/* A line being read on a machine as it boots, with text typed into it. */
static void line_start(const char *text)
{
    sys_init();
    manifold_set_paced(false);
    start("US");
    rln_read_line(line_read, NULL, NULL);
    line_loop();
    typed_push(text, strlen(text));
    line_loop();
}

/* Enter ends the line, and what it holds is returned. */
static const char *line_end(void)
{
    line_got[0] = 0;
    typed_push("\r", 1);
    line_loop();
    return line_got;
}

/* CapsLock shifts only the keys the layout says it does, and Shift then
 * undoes it. The digits are not among them. */
UTEST(keymap, caps_lock_shifts_only_the_keys_it_affects)
{
    start("US");
    tap(0, HID_KEY_CAPS_LOCK);
    ASSERT_TRUE(layout_use_caps(layout_named("US"), HID_KEY_A));
    ASSERT_FALSE(layout_use_caps(layout_named("US"), KEY_1));
    tap(0, HID_KEY_A);
    tap(LSHIFT, HID_KEY_A);
    tap(0, KEY_1);
    tap(LSHIFT, KEY_1);
    tap(0, KEY_APOSTROPHE);
    ASSERT_STREQ(typed(), "Aa1!'");
}

/* What a key typed, ASSERT_TYPES pressing it with its modifiers already
 * down and letting it go: every byte, NULs and all. */
#define ASSERT_TYPES(mod, usage, want)                       \
    do                                                       \
    {                                                        \
        char typed_[TYPED_QUEUE_SIZE];                       \
        keys(mod, 0);                                        \
        keys(mod, usage);                                    \
        keys(mod, 0);                                        \
        size_t n_ = typed_read(typed_, sizeof typed_);       \
        ASSERT_EQ(n_, sizeof(want) - 1);                     \
        ASSERT_EQ(memcmp(typed_, want, n_), 0);              \
    } while (0)

/* NumLock starts on, where the keypad types the layout's digits, and
 * Shift over it navigates with the Shift used up; off, the digits are the
 * navigation keys they share. A keypad key's character is typed whatever
 * Ctrl or Alt says. */
UTEST(keymap, the_keypad_follows_num_lock)
{
    start("US");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_8, "8");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_DECIMAL, ".");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_ADD, "+");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_COMMA, ",");
    ASSERT_TYPES(LSHIFT, HID_KEY_KEYPAD_8, "\x1B[A");
    ASSERT_TYPES(LSHIFT, HID_KEY_KEYPAD_5, "\x1B[E");
    ASSERT_TYPES(LCTRL, HID_KEY_KEYPAD_DIVIDE, "/");
    ASSERT_TYPES(LCTRL, HID_KEY_KEYPAD_8, "8");

    ASSERT_TYPES(0, HID_KEY_NUM_LOCK, "");
    ASSERT_EQ(keyboard_get_locks() & KEYBOARD_LED_NUMLOCK, 0);
    ASSERT_TYPES(0, HID_KEY_KEYPAD_8, "\x1B[A");
    ASSERT_TYPES(LSHIFT, HID_KEY_KEYPAD_8, "\x1B[1;2A");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_1, "\x1B[F");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_0, "\x1B[2~");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_DECIMAL, "\x1B[3~");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_5, "\x1B[E");
    ASSERT_TYPES(LALT, HID_KEY_KEYPAD_ADD, "+");
    ASSERT_TYPES(LALT, HID_KEY_KEYPAD_ENTER, "\r");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_ADD, "+");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_COMMA, ",");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_ENTER, "\r");
}

/* Right Alt is AltGr on US-INTL: e acute and, with Shift, E acute, which
 * CP437 has at 0x82 and 0x90. Left Alt there is still Meta. */
UTEST(keymap, altgr_types_the_layouts_third_column)
{
    start("US-INTL");
    tap(RALT, KEY_E);
    tap(RALT | LSHIFT, KEY_E);
    tap(LALT, KEY_E);
    ASSERT_STREQ(typed(), "\x82\x90\33e");
}

/* The apostrophe is a dead key on US-INTL, and types nothing until the
 * key after it. */
UTEST(keymap, a_dead_key_composes_with_the_next_key)
{
    start("US-INTL");
    tap(0, KEY_APOSTROPHE);
    ASSERT_STREQ(typed(), "");
    tap(0, KEY_E);
    ASSERT_STREQ(typed(), "\x82");
    /* Shift's apostrophe, the quote, is a dead key too: a umlaut. */
    tap(LSHIFT, KEY_APOSTROPHE);
    tap(0, HID_KEY_A);
    ASSERT_STREQ(typed(), "\x84");
}

UTEST(keymap, space_after_a_dead_key_types_the_mark_alone)
{
    start("US-INTL");
    tap(0, KEY_APOSTROPHE);
    tap(0, HID_KEY_SPACE);
    ASSERT_STREQ(typed(), "'");
}

/* Backspace sends DEL, which takes the dead key back. */
UTEST(keymap, backspace_after_a_dead_key_cancels_it)
{
    start("US-INTL");
    tap(0, KEY_APOSTROPHE);
    tap(0, HID_KEY_BACKSPACE);
    ASSERT_STREQ(typed(), "");
    tap(0, KEY_E);
    ASSERT_STREQ(typed(), "e");
}

UTEST(keymap, a_pair_that_composes_nothing_types_both)
{
    start("US-INTL");
    tap(0, KEY_APOSTROPHE);
    tap(0, KEY_S);
    tap(0, KEY_APOSTROPHE);
    tap(0, KEY_APOSTROPHE);
    ASSERT_STREQ(typed(), "'s''");
}

/* y acute is in the layout's table but not in CP437, so the pair types
 * both, as one the table has not got does. */
UTEST(keymap, a_pair_whose_result_the_code_page_lacks_types_both)
{
    start("US-INTL");
    tap(0, KEY_APOSTROPHE);
    tap(0, KEY_Y);
    ASSERT_STREQ(typed(), "'y");
}

/* A key with a sequence of its own types the dead key first. */
UTEST(keymap, a_sequence_after_a_dead_key_follows_the_mark)
{
    start("US-INTL");
    tap(0, KEY_APOSTROPHE);
    tap(0, HID_KEY_ARROW_LEFT);
    ASSERT_STREQ(typed(), "'\33[D");
}

/* Alt held over the keypad's digits types the character of that code in
 * the code page, as Alt goes up. */
UTEST(keymap, an_alt_code_is_typed_as_alt_goes_up)
{
    start("US");
    keys(LALT, 0);
    tap(LALT, HID_KEY_KEYPAD_6);
    tap(LALT, HID_KEY_KEYPAD_5);
    ASSERT_STREQ(typed(), "");
    keys(0, 0);
    ASSERT_STREQ(typed(), "A");
    /* Right Alt does it too, and a leading zero is just a digit. */
    keys(RALT, 0);
    tap(RALT, HID_KEY_KEYPAD_0);
    tap(RALT, HID_KEY_KEYPAD_1);
    tap(RALT, HID_KEY_KEYPAD_3);
    tap(RALT, HID_KEY_KEYPAD_0);
    keys(0, 0);
    ASSERT_STREQ(typed(), "\x82");
}

/* Once a code has begun, every key until Alt goes up belongs to it, and a
 * code of zero types nothing. */
UTEST(keymap, keys_inside_an_alt_code_type_nothing)
{
    start("US");
    keys(LALT, 0);
    tap(LALT, HID_KEY_KEYPAD_0);
    tap(LALT, HID_KEY_A);
    tap(LALT, HID_KEY_ENTER);
    keys(0, 0);
    ASSERT_STREQ(typed(), "");
    /* Enter inside a code sends nothing, and the code is typed. */
    keys(LALT, 0);
    tap(LALT, HID_KEY_KEYPAD_6);
    tap(LALT, HID_KEY_ENTER);
    ASSERT_STREQ(typed(), "");
    keys(0, 0);
    ASSERT_STREQ(typed(), "\x06");
}

/* With NumLock off the keypad is navigation, and Alt is a modifier of it. */
UTEST(keymap, no_alt_code_with_num_lock_off)
{
    start("US");
    tap(0, HID_KEY_NUM_LOCK);
    keys(LALT, 0);
    tap(LALT, HID_KEY_KEYPAD_8);
    keys(0, 0);
    ASSERT_STREQ(typed(), "\33[1;3A");
}

/* Each lock key flips its lock and its LED, and types nothing. */
UTEST(keymap, lock_keys_flip_their_lock_and_led)
{
    start("US");
    tap(0, HID_KEY_CAPS_LOCK);
    ASSERT_EQ(keyboard_get_locks(), KEYBOARD_LED_NUMLOCK | KEYBOARD_LED_CAPSLOCK);
    ASSERT_EQ(leds_last, KEYBOARD_LED_NUMLOCK | KEYBOARD_LED_CAPSLOCK);
    tap(0, HID_KEY_SCROLL_LOCK);
    ASSERT_EQ(leds_last, KEYBOARD_LED_NUMLOCK | KEYBOARD_LED_CAPSLOCK |
                             KEYBOARD_LED_SCROLLLOCK);
    tap(0, HID_KEY_NUM_LOCK);
    tap(0, HID_KEY_CAPS_LOCK);
    ASSERT_EQ(keyboard_get_locks(), KEYBOARD_LED_SCROLLLOCK);
    ASSERT_EQ(leds_last, KEYBOARD_LED_SCROLLLOCK);
    tap(0, HID_KEY_SCROLL_LOCK);
    ASSERT_EQ(keyboard_get_locks(), 0);
    ASSERT_EQ(leds_calls, 5);
    ASSERT_STREQ(typed(), "");
}

/* With no line being read, a cut key types what the key types: the
 * Ctrl-X byte for Ctrl-Shift-X, and Shift-Delete's sequence. */
UTEST(keymap, a_cut_chord_with_no_line_read_types_its_bytes)
{
    start("US");
    tap(LCTRL | LSHIFT, HID_KEY_X);
    tap(LSHIFT, HID_KEY_DELETE);
    ASSERT_STREQ(typed(), "\x18\33[3;2~");
}

/* A cut key types any dead key waiting before its own mark. */
UTEST(keymap, a_cut_chord_types_a_waiting_dead_key_first)
{
    start("US-INTL");
    tap(0, KEY_APOSTROPHE);
    tap(LSHIFT, HID_KEY_DELETE);
    ASSERT_STREQ(typed(), "'\33[3;2~");
}

/* Alt-F4 and Ctrl-Alt-Delete act only with a program to end or a monitor
 * to break to. This machine has neither running, so they type. */
UTEST(keymap, process_chords_type_when_there_is_nothing_to_end)
{
    start("US");
    tap(LALT, HID_KEY_F4);
    tap(LCTRL | LALT, HID_KEY_DELETE);
    ASSERT_STREQ(typed(), "\33[1;3S\33[3;7~");
}

/* GUI-Space types through the next layout of the SET KB list, going
 * around at the end, and types nothing itself. HID usage 0x1C is y on US
 * and z on DE. */
UTEST(keymap, gui_space_cycles_the_layout_list)
{
    start("US");
    ASSERT_TRUE(layout_set_list("US DE"));
    tap(0, KEY_Y);
    keys(LGUI, 0);
    tap(LGUI, HID_KEY_SPACE);
    keys(0, 0);
    tap(0, KEY_Y);
    tap(LGUI, HID_KEY_SPACE);
    tap(0, KEY_Y);
    ASSERT_STREQ(typed(), "yzy");
    ASSERT_TRUE(layout_set_list("US"));
}

/* Ctrl with 2 and with Space types a zero byte, and Ctrl with 3 an ESC, as
 * xterm and the Linux console do, and a peek at the queue takes nothing. */
UTEST(keymap, ctrl_types_what_xterm_types)
{
    start("US");
    ASSERT_TYPES(LCTRL, KEY_1 + 1, "\0");
    ASSERT_TYPES(LCTRL, HID_KEY_SPACE, "\0");
    keys(LCTRL, KEY_1 + 2);
    keys(LCTRL, 0);
    keys(LCTRL, HID_KEY_SPACE);
    keys(0, 0);
    ASSERT_EQ(typed_peek(0), 0x1B);
    ASSERT_EQ(typed_peek(1), 0);
    ASSERT_EQ(typed_peek(2), -1);
    char buf[8];
    ASSERT_EQ(typed_read(buf, sizeof buf), (size_t)2);
    ASSERT_EQ(memcmp(buf, "\x1B\0", 2), 0);
}

/* A dead key composes in the code page that runs: a with tilde is 0xC6
 * in CP850 and is not in CP437. */
UTEST(keymap, dead_keys_follow_a_code_page_change)
{
    start("US-INTL");
    oem_set_code_page_run(437);
    tap(LSHIFT, 0x35); /* the tilde, a dead key */
    tap(0, HID_KEY_A);
    ASSERT_STREQ(typed(), "~a");
    oem_set_code_page_run(850);
    tap(LSHIFT, 0x35);
    tap(0, HID_KEY_A);
    ASSERT_STREQ(typed(), "\xC6");
    oem_set_code_page_run(437);
}

/* Enter, Tab, Escape and Backspace type what they type on every layout,
 * the GUI key changes nothing but its own chords, and Ctrl and Alt over
 * them type xterm's. GUI-Space goes on to DE, the list's next. */
UTEST(keymap, enter_tab_escape_and_backspace_ask_no_layout)
{
    start("US");
    ASSERT_TRUE(layout_set_list("US DE"));
    for (int layout = 0; layout < 2; layout++)
    {
        ASSERT_TYPES(0, HID_KEY_ENTER, "\r");
        ASSERT_TYPES(0, HID_KEY_KEYPAD_ENTER, "\r");
        ASSERT_TYPES(0, HID_KEY_TAB, "\t");
        ASSERT_TYPES(0, HID_KEY_ESCAPE, "\x1B");
        ASSERT_TYPES(0, HID_KEY_BACKSPACE, "\x7F");
        ASSERT_TYPES(LSHIFT, HID_KEY_TAB, "\x1B[Z");
        ASSERT_TYPES(LGUI, HID_KEY_ENTER, "\r");
        ASSERT_TYPES(LGUI, HID_KEY_ARROW_UP, "\x1B[A");
        ASSERT_TYPES(LGUI, 0x10, "m");
        ASSERT_TYPES(LGUI | LCTRL, 0x10, "\r");
        /* Ctrl types a character it has no control byte for. */
        ASSERT_TYPES(LCTRL, KEY_1, "1");
        ASSERT_TYPES(LCTRL, HID_KEY_ENTER, "\r");
        ASSERT_TYPES(LCTRL, HID_KEY_BACKSPACE, "\b");
        ASSERT_TYPES(LALT, HID_KEY_ENTER, "\x1B\r");
        ASSERT_TYPES(RALT, HID_KEY_TAB, "\x1B\t");
        ASSERT_TYPES(LALT, HID_KEY_BACKSPACE, "\x1B\x7F");
        ASSERT_TYPES(LCTRL | LALT, HID_KEY_BACKSPACE, "\x1B\b");
        ASSERT_TYPES(LGUI, HID_KEY_SPACE, "");
    }
    ASSERT_TYPES(0, KEY_Y, "y");
    ASSERT_TRUE(layout_set_list("US"));
}

UTEST(keymap, function_and_navigation_keys_send_their_sequences)
{
    start("US");
    ASSERT_TYPES(0, HID_KEY_ARROW_UP, "\x1B[A");
    ASSERT_TYPES(LSHIFT, HID_KEY_ARROW_UP, "\x1B[1;2A");
    ASSERT_TYPES(0, HID_KEY_F1, "\x1BOP");
    ASSERT_TYPES(LCTRL | LALT, HID_KEY_F12, "\x1B[24;7~");
    ASSERT_TYPES(0, HID_KEY_DELETE, "\x1B[3~");
    ASSERT_TYPES(0, HID_KEY_SCROLL_LOCK, "");
}

/* The terminal's key modes reach the keys through the encoder: cursor
 * keys, newline mode, the application keypad, which waits for NumLock to
 * go off or for Shift, and VT52 mode, which changes only a VT52's keys. */
UTEST(keymap, the_keys_follow_the_terminal_modes)
{
    start("US");
    vterm.app_cursor = true;
    ASSERT_TYPES(0, HID_KEY_ARROW_UP, "\x1BOA");
    ASSERT_TYPES(LSHIFT, HID_KEY_ARROW_UP, "\x1B[1;2A");
    ASSERT_TYPES(LSHIFT, HID_KEY_KEYPAD_8, "\x1BOA");
    vterm.app_cursor = false;

    vterm.newline_mode = true;
    ASSERT_TYPES(0, HID_KEY_ENTER, "\r\n");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_ENTER, "\r\n");
    ASSERT_TYPES(LALT, HID_KEY_ENTER, "\x1B\r\n");
    /* Ctrl-M is a character, not the Return key. */
    ASSERT_TYPES(LCTRL, 0x10, "\r");
    vterm.newline_mode = false;

    vterm.app_keypad = true;
    ASSERT_TYPES(0, HID_KEY_KEYPAD_8, "8");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_ADD, "+");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_ENTER, "\r");
    ASSERT_TYPES(LSHIFT, HID_KEY_KEYPAD_8, "\x1BOx");
    ASSERT_TYPES(LSHIFT, HID_KEY_KEYPAD_ADD, "\x1BOk");
    ASSERT_TYPES(0, HID_KEY_NUM_LOCK, "");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_8, "\x1BOx");
    ASSERT_TYPES(LSHIFT, HID_KEY_KEYPAD_5, "\x1BO2u");
    /* Plus is xterm's, and a keypad that has a comma sends a VT100's. */
    ASSERT_TYPES(0, HID_KEY_KEYPAD_ADD, "\x1BOk");
    ASSERT_TYPES(LCTRL, HID_KEY_KEYPAD_ADD, "\x1BO5k");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_COMMA, "\x1BOl");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_SUBTRACT, "\x1BOm");
    ASSERT_TYPES(0, HID_KEY_KEYPAD_ENTER, "\x1BOM");
    vterm.vt52 = true;
    ASSERT_TYPES(0, HID_KEY_KEYPAD_8, "\x1B?x");
    ASSERT_TYPES(LCTRL, HID_KEY_KEYPAD_ADD, "\x1B?k");
    ASSERT_TYPES(0, HID_KEY_ARROW_UP, "\x1B" "A");
    ASSERT_TYPES(LCTRL, HID_KEY_ARROW_UP, "\x1B" "A");
    ASSERT_TYPES(0, HID_KEY_F1, "\x1BP");
    ASSERT_TYPES(LCTRL, HID_KEY_DELETE, "\x1B[3~");
    ASSERT_TYPES(LALT, HID_KEY_A, "\x1B" "a");
    ASSERT_TYPES(LSHIFT, HID_KEY_TAB, "\x1B[Z");
    vterm.vt52 = false;
    vterm.app_keypad = false;
}

/* A dead key waiting is typed before a key the layout does not type: Enter,
 * Tab and their Alt chords, and Enter in newline mode. */
UTEST(keymap, a_dead_key_ends_at_a_key_the_layout_does_not_type)
{
    start("US-INTL");
    ASSERT_TYPES(0, KEY_APOSTROPHE, "");
    ASSERT_TYPES(0, HID_KEY_ENTER, "'\r");
    ASSERT_TYPES(0, KEY_APOSTROPHE, "");
    ASSERT_TYPES(0, HID_KEY_TAB, "'\t");
    ASSERT_TYPES(0, KEY_APOSTROPHE, "");
    ASSERT_TYPES(LALT, HID_KEY_ENTER, "'\x1B\r");
    ASSERT_TYPES(0, KEY_APOSTROPHE, "");
    ASSERT_TYPES(LALT, HID_KEY_BACKSPACE, "'\x1B\x7F");
    ASSERT_TYPES(0, KEY_APOSTROPHE, "");
    vterm.newline_mode = true;
    ASSERT_TYPES(0, HID_KEY_ENTER, "'\r\n");
    vterm.newline_mode = false;
    ASSERT_TYPES(0, KEY_E, "e");
}

UTEST_MAIN_EMU()
