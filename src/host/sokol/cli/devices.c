/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/devices.h"
#include "core/hid/gamepad.h"
#include "core/hid/keyboard.h"
#include "core/hid/mouse.h"
#include "core/hid/tablet.h"
#include "core/hid/usage.h"
#include "core/sys/event.h"
#include <stdio.h>
#include <string.h>

/* How far the devices went since the start, where the program only finds the low 8
 * bits. The mouse's motion is in the units of event_mouse_t. */
static struct
{
    int64_t mouse_x, mouse_y, mouse_wheel, mouse_pan;
    int64_t tablet_wheel, tablet_pan;
    uint8_t mouse_buttons;

    /* The gamepads that a script connected. */
    event_gamepads_t pads;
    bool pads_were; /* there was one at the last report */
} devices;

static bool devices_same(const char *word, const value_t *text)
{
    return text->kind == VALUE_TEXT && strlen(word) == text->count && !memcmp(word, text->text, text->count);
}

static value_status_t devices_no(value_pool_t *pool, const char *device, const value_t *key)
{
    if (key->kind == VALUE_TEXT)
        return value_fail(pool, VALUE_KEY, "'%s' has no attribute '%.*s'", device, (int)key->count, key->text);
    return value_fail(pool, VALUE_KEY, "'%s' has no key %s", device, value_shown(pool, key));
}

static value_status_t devices_flag(value_pool_t *pool, const value_t *v, bool *out)
{
    int64_t number;
    const value_status_t status = value_as_number(pool, "value", v, &number);
    *out = number != 0;
    return status;
}

static void devices_bit(uint8_t *bits, uint8_t bit, bool on)
{
    *bits = (uint8_t)(on ? *bits | bit : *bits & ~bit);
}

static value_entry_t devices_entry(const char *key, value_t v)
{
    return (value_entry_t){.key = key, .code = -1, .value = v};
}

/* ---------------- keyboard ---------------- */

/* The keys with a name instead of a character. Letters, digits, function keys
 * and the keypad's digits are named by devices_key_names. */
static const struct
{
    const char *name;
    uint8_t usage;
} devices_named[] = {
    {"enter", 0x28},
    {"escape", 0x29},
    {"backspace", 0x2A},
    {"tab", 0x2B},
    {"up", 0x52},
    {"down", 0x51},
    {"left", 0x50},
    {"right", 0x4F},
    {"home", 0x4A},
    {"end", 0x4D},
    {"insert", 0x49},
    {"delete", 0x4C},
    {"pageup", 0x4B},
    {"pagedown", 0x4E},
    {"kpenter", 0x58},
    {"space", 0x2C},
    {"minus", 0x2D},
    {"equal", 0x2E},
    {"leftbracket", 0x2F},
    {"rightbracket", 0x30},
    {"backslash", 0x31},
    {"semicolon", 0x33},
    {"apostrophe", 0x34},
    {"grave", 0x35},
    {"comma", 0x36},
    {"period", 0x37},
    {"slash", 0x38},
    {"capslock", 0x39},
    {"printscreen", 0x46},
    {"scrolllock", 0x47},
    {"pause", 0x48},
    {"numlock", 0x53},
    {"menu", 0x65},
    {"kpdivide", 0x54},
    {"kpmultiply", 0x55},
    {"kpsubtract", 0x56},
    {"kpadd", 0x57},
    {"kpdecimal", 0x63},
    {"kpequal", 0x67},
    {"lctrl", 0xE0},
    {"lshift", 0xE1},
    {"lalt", 0xE2},
    {"lsuper", 0xE3},
    {"rctrl", 0xE4},
    {"rshift", 0xE5},
    {"ralt", 0xE6},
    {"rsuper", 0xE7},
};

static const struct
{
    const char *name;
    uint8_t led;
} devices_locks[] = {
    {"num", KEYBOARD_LED_NUMLOCK},
    {"caps", KEYBOARD_LED_CAPSLOCK},
    {"scroll", KEYBOARD_LED_SCROLLLOCK},
};

/* The usages of keys begin at 4. One without a name has its number for one. */
#define DEVICES_FIRST_KEY 4
typedef char devices_key_name_t[16];
static const devices_key_name_t *devices_key_names(void)
{
    static devices_key_name_t names[256];
    if (names[DEVICES_FIRST_KEY][0])
        return names;
    for (int usage = DEVICES_FIRST_KEY; usage < 256; usage++)
    {
        char *name = names[usage];
        if (usage < 0x1E)
            snprintf(name, sizeof *names, "%c", 'a' + usage - 0x04);
        else if (usage < 0x28)
            snprintf(name, sizeof *names, "%d", (usage - 0x1E + 1) % 10);
        else if (usage >= 0x3A && usage < 0x46)
            snprintf(name, sizeof *names, "f%d", usage - 0x3A + 1);
        else if (usage >= 0x59 && usage < 0x63)
            snprintf(name, sizeof *names, "kp%d", (usage - 0x59 + 1) % 10);
        else
            snprintf(name, sizeof *names, "0x%02X", usage);
    }
    for (size_t i = 0; i < sizeof devices_named / sizeof *devices_named; i++)
        snprintf(names[devices_named[i].usage], sizeof *names, "%s", devices_named[i].name);
    return names;
}

uint8_t devices_key(const char *name, size_t len)
{
    const devices_key_name_t *names = devices_key_names();
    int usage = 255;
    while (usage >= DEVICES_FIRST_KEY && (strlen(names[usage]) != len || memcmp(names[usage], name, len)))
        usage--;
    return usage < DEVICES_FIRST_KEY ? 0 : (uint8_t)usage;
}

static value_t devices_keyboard(value_pool_t *pool)
{
    enum { KEYS = 256 - DEVICES_FIRST_KEY, LOCKS = sizeof devices_locks / sizeof *devices_locks };
    const devices_key_name_t *names = devices_key_names();
    value_entry_t *entries = value_alloc(pool, (KEYS + LOCKS) * sizeof *entries);
    for (int i = 0; i < KEYS; i++)
    {
        const int usage = i + DEVICES_FIRST_KEY;
        entries[i] = (value_entry_t){names[usage], usage, value_bool(keyboard_key_down((uint8_t)usage))};
    }
    for (int i = 0; i < LOCKS; i++)
        entries[KEYS + i] = devices_entry(devices_locks[i].name, value_bool(keyboard_get_locks() & devices_locks[i].led));
    return value_hash("keyboard", entries, KEYS + LOCKS, true);
}

static value_status_t devices_set_keyboard(value_pool_t *pool, const value_t *key, const value_t *v)
{
    bool on;
    const value_status_t status = devices_flag(pool, v, &on);
    if (status != VALUE_OK)
        return status;
    for (size_t i = 0; i < sizeof devices_locks / sizeof *devices_locks; i++)
        if (devices_same(devices_locks[i].name, key))
        {
            uint8_t locks = keyboard_get_locks();
            devices_bit(&locks, devices_locks[i].led, on);
            event_locks(locks);
            return VALUE_OK;
        }
    int64_t usage;
    if (key->kind == VALUE_TEXT)
        usage = devices_key(key->text, key->count);
    else if (value_in_range(pool, "key", key, DEVICES_FIRST_KEY, 255, &usage) != VALUE_OK)
        usage = 0;
    if (!usage)
        return devices_no(pool, "keyboard", key);
    /* The key goes into the keyboard's bitmap only; text is typed with input. */
    event_key(&(event_key_t){.usage = (uint8_t)usage, .down = on});
    return VALUE_OK;
}

/* ---------------- gamepad ---------------- */

static const struct
{
    const char *name;
    gamepad_button_t button;
} devices_pad_buttons[] = {
    {"up", GAMEPAD_BTN_DPAD_UP},
    {"down", GAMEPAD_BTN_DPAD_DOWN},
    {"left", GAMEPAD_BTN_DPAD_LEFT},
    {"right", GAMEPAD_BTN_DPAD_RIGHT},
    {"a", GAMEPAD_BTN_A},
    {"b", GAMEPAD_BTN_B},
    {"c", GAMEPAD_BTN_C},
    {"x", GAMEPAD_BTN_X},
    {"y", GAMEPAD_BTN_Y},
    {"z", GAMEPAD_BTN_Z},
    {"l1", GAMEPAD_BTN_L1},
    {"r1", GAMEPAD_BTN_R1},
    {"l2", GAMEPAD_BTN_L2},
    {"r2", GAMEPAD_BTN_R2},
    {"select", GAMEPAD_BTN_SELECT},
    {"start", GAMEPAD_BTN_START},
    {"home", GAMEPAD_BTN_HOME},
    {"l3", GAMEPAD_BTN_L3},
    {"r3", GAMEPAD_BTN_R3},
};
#define DEVICES_PAD_BUTTONS (sizeof devices_pad_buttons / sizeof *devices_pad_buttons)

/* By GAMEPAD_TYPE_. */
static const char *const devices_pad_types[] = {NULL, "western", "eastern", "playstation"};

static value_t devices_pad(value_pool_t *pool, int player)
{
    const gamepad_state_t s = gamepad_state(player);
    const char *type = devices_pad_types[(s.dpad & GAMEPAD_FEAT_TYPE_MASK) >> 4];
    value_entry_t *entries = value_alloc(pool, (DEVICES_PAD_BUTTONS + 9) * sizeof *entries);
    size_t n = 0;
    entries[n++] = devices_entry("connected", value_bool(s.dpad & GAMEPAD_FEAT_CONNECTED));
    entries[n++] = devices_entry("type", type ? value_string(type) : value_none());
    entries[n++] = devices_entry("sticks", value_bool(s.dpad & GAMEPAD_FEAT_STICKS));
    for (size_t i = 0; i < DEVICES_PAD_BUTTONS; i++)
        entries[n++] = devices_entry(devices_pad_buttons[i].name,
                                     value_bool(gamepad_button_down(devices_pad_buttons[i].button, &s)));
    entries[n++] = devices_entry("lx", value_number(s.lx));
    entries[n++] = devices_entry("ly", value_number(s.ly));
    entries[n++] = devices_entry("rx", value_number(s.rx));
    entries[n++] = devices_entry("ry", value_number(s.ry));
    entries[n++] = devices_entry("lt", value_number(s.lt));
    entries[n++] = devices_entry("rt", value_number(s.rt));
    return value_hash("gamepad", entries, n, true);
}

void devices_restate(void)
{
    bool any = false;
    for (int i = 0; i < GAMEPAD_PLAYERS; i++)
        any = any || devices.pads.pad[i].id;
    if (any || devices.pads_were)
        event_gamepads(&devices.pads);
    devices.pads_were = any;
}

static value_status_t devices_set_pad(value_pool_t *pool, int player, const value_t *key, const value_t *v)
{
    gamepad_host_t *pad = &devices.pads.pad[player];
    value_status_t status = VALUE_OK;
    bool on;
    if (devices_same("connected", key))
    {
        status = devices_flag(pool, v, &on);
        if (status == VALUE_OK)
            *pad = (gamepad_host_t){.id = on ? (uint64_t)player + 1 : 0};
        devices.pads_were = true;
        devices_restate();
        return status;
    }
    if (!pad->id)
        return value_fail(pool, VALUE_REFUSED, "gamepad[%d] is not connected", player);
    int8_t *const sticks[] = {&pad->lx, &pad->ly, &pad->rx, &pad->ry};
    uint8_t *const triggers[] = {&pad->lt, &pad->rt};
    static const char *const stick_names[] = {"lx", "ly", "rx", "ry"}, *const trigger_names[] = {"lt", "rt"};
    int64_t number;
    bool known = false;
    for (int i = 0; i < 4 && !known; i++)
        if ((known = devices_same(stick_names[i], key)) &&
            (status = value_in_range(pool, stick_names[i], v, -128, 127, &number)) == VALUE_OK)
            *sticks[i] = (int8_t)number;
    for (int i = 0; i < 2 && !known; i++)
        if ((known = devices_same(trigger_names[i], key)) &&
            (status = value_in_range(pool, trigger_names[i], v, 0, 255, &number)) == VALUE_OK)
            *triggers[i] = (uint8_t)number;
    for (size_t i = 0; i < DEVICES_PAD_BUTTONS && !known; i++)
        if ((known = devices_same(devices_pad_buttons[i].name, key)) &&
            (status = devices_flag(pool, v, &on)) == VALUE_OK)
            gamepad_button_apply(devices_pad_buttons[i].button, on, &pad->dpad, &pad->button0, &pad->button1);
    if (!known && (known = devices_same("sticks", key)))
    {
        status = devices_flag(pool, v, &on);
        if (status == VALUE_OK)
            pad->sticks = on;
    }
    if (!known && (known = devices_same("type", key)))
    {
        int type = v->kind == VALUE_NONE ? 0 : 3;
        while (type && !devices_same(devices_pad_types[type], v))
            type--;
        if (!type && v->kind != VALUE_NONE)
            return value_fail(pool, VALUE_RANGE, "unknown gamepad type %s", value_shown(pool, v));
        pad->type = (uint8_t)type;
    }
    if (!known)
        return devices_no(pool, "gamepad", key);
    devices_restate();
    return status;
}

/* ---------------- mouse and tablet ---------------- */

/* The mouse has them in HID order, and the tablet's flags are the same. */
static const char *const devices_buttons[] = {"left", "right", "middle", "back", "forward"};
#define DEVICES_BUTTONS 5
_Static_assert(TABLET_FLAG_BUTTONS == (1 << DEVICES_BUTTONS) - 1, "a flag for each button");

/* The most that an event can move at once. */
#define DEVICES_STEP 32767

static size_t devices_put_buttons(value_entry_t *entries, size_t n, uint8_t buttons)
{
    for (int i = 0; i < DEVICES_BUTTONS; i++)
        entries[n++] = devices_entry(devices_buttons[i], value_bool(buttons >> i & 1));
    return n;
}

/* The button that a key names, as its bit, or 0. */
static uint8_t devices_button(const value_t *key)
{
    for (int i = 0; i < DEVICES_BUTTONS; i++)
        if (devices_same(devices_buttons[i], key))
            return (uint8_t)(1 << i);
    return 0;
}

static int32_t devices_step(int64_t *left)
{
    const int64_t step = *left > DEVICES_STEP ? DEVICES_STEP : *left < -DEVICES_STEP ? -DEVICES_STEP : *left;
    *left -= step;
    return (int32_t)step;
}

static void devices_mouse_event(const event_mouse_t *m)
{
    devices.mouse_x += m->dx;
    devices.mouse_y += m->dy;
    devices.mouse_wheel += m->wheel;
    devices.mouse_pan += m->pan;
    devices.tablet_wheel += m->wheel;
    devices.tablet_pan += m->pan;
    devices.mouse_buttons = m->gone ? 0 : m->buttons;
    event_mouse(m);
}

static void devices_wheel_event(const event_wheel_t *w)
{
    devices.tablet_wheel += w->wheel;
    devices.tablet_pan += w->pan;
    event_wheel(w);
}

static value_t devices_mouse(value_pool_t *pool)
{
    value_entry_t *entries = value_alloc(pool, (4 + DEVICES_BUTTONS) * sizeof *entries);
    entries[0] = devices_entry("x", value_number(devices.mouse_x / MOUSE_ONE));
    entries[1] = devices_entry("y", value_number(devices.mouse_y / MOUSE_ONE));
    entries[2] = devices_entry("wheel", value_number(devices.mouse_wheel));
    entries[3] = devices_entry("pan", value_number(devices.mouse_pan));
    return value_hash("mouse", entries, devices_put_buttons(entries, 4, devices.mouse_buttons), true);
}

static value_status_t devices_set_mouse(value_pool_t *pool, const value_t *key, const value_t *v)
{
    const uint8_t button = devices_button(key);
    if (button)
    {
        bool on;
        const value_status_t status = devices_flag(pool, v, &on);
        uint8_t buttons = devices.mouse_buttons;
        devices_bit(&buttons, button, on);
        if (status == VALUE_OK)
            devices_mouse_event(&(event_mouse_t){.buttons = buttons});
        return status;
    }
    static const char *const names[] = {"x", "y", "wheel", "pan"};
    const int64_t at[] = {devices.mouse_x / MOUSE_ONE, devices.mouse_y / MOUSE_ONE, devices.mouse_wheel,
                          devices.mouse_pan};
    int axis = 0;
    while (axis < 4 && !devices_same(names[axis], key))
        axis++;
    if (axis == 4)
        return devices_no(pool, "mouse", key);
    int64_t to;
    const value_status_t status = value_in_range(pool, names[axis], v, INT32_MIN, INT32_MAX, &to);
    for (int64_t left = to - at[axis]; status == VALUE_OK && left;)
    {
        event_mouse_t m = {.buttons = devices.mouse_buttons};
        const int32_t step = devices_step(&left);
        if (axis < 2)
            *(axis ? &m.dy : &m.dx) = step * MOUSE_ONE;
        else
            *(axis == 2 ? &m.wheel : &m.pan) = (int16_t)step;
        devices_mouse_event(&m);
    }
    return status;
}

/* A finger is down and does not hover. */
static bool devices_touches(const tablet_contact_t *c)
{
    return (c->flags & TABLET_FLAG_LEFT) && !(c->flags & TABLET_FLAG_HOVER);
}

static value_t devices_tablet(value_pool_t *pool)
{
    value_t *touches = value_alloc(pool, TABLET_MAX_CONTACTS * sizeof *touches);
    size_t count = 0;
    for (int i = 0; i < TABLET_MAX_CONTACTS; i++)
    {
        const tablet_contact_t c = tablet_contact(i);
        if (!devices_touches(&c))
            continue;
        value_t *at = value_alloc(pool, 2 * sizeof *at);
        at[0] = value_number(c.x);
        at[1] = value_number(c.y);
        touches[count++] = value_list(at, 2);
    }
    const tablet_contact_t c = tablet_contact(0);
    value_entry_t *entries = value_alloc(pool, (6 + DEVICES_BUTTONS) * sizeof *entries);
    size_t n = 0;
    entries[n++] = devices_entry("x", value_number(c.x));
    entries[n++] = devices_entry("y", value_number(c.y));
    entries[n++] = devices_entry("wheel", value_number(devices.tablet_wheel));
    entries[n++] = devices_entry("pan", value_number(devices.tablet_pan));
    entries[n++] = devices_entry("hover", value_bool(c.flags & TABLET_FLAG_HOVER));
    n = devices_put_buttons(entries, n, c.flags);
    entries[n++] = devices_entry("touch", value_list(touches, count));
    return value_hash("tablet", entries, n, true);
}

static value_status_t devices_touch(value_pool_t *pool, const value_t *v)
{
    event_tablet_t t = {0};
    if (v->kind != VALUE_LIST)
        return value_fail(pool, VALUE_TYPE, "touch must be a list of [x, y], not %s", value_shown(pool, v));
    if (v->count > EVENT_CONTACTS)
        return value_fail(pool, VALUE_RANGE, "expected at most %d touches, got %d", EVENT_CONTACTS, (int)v->count);
    for (size_t i = 0; i < v->count; i++)
    {
        const value_t *at = &v->list[i];
        int64_t place[2];
        if (at->kind != VALUE_LIST || at->count != 2)
            return value_fail(pool, VALUE_TYPE, "touch must be a list of [x, y], not %s", value_shown(pool, v));
        for (int k = 0; k < 2; k++)
        {
            const value_status_t status = value_in_range(pool, k ? "y" : "x", &at->list[k], INT16_MIN, INT16_MAX, &place[k]);
            if (status != VALUE_OK)
                return status;
        }
        t.at[i] = (tablet_contact_t){(int16_t)place[0], (int16_t)place[1], TABLET_FLAG_LEFT};
    }
    t.n = (uint8_t)v->count;
    tablet_host_mouse_gone();
    event_tablet(&t);
    return VALUE_OK;
}

static value_status_t devices_set_tablet(value_pool_t *pool, const value_t *key, const value_t *v)
{
    if (devices_same("touch", key))
        return devices_touch(pool, v);
    value_status_t status;
    int64_t number;
    const bool pan = devices_same("pan", key);
    if (pan || devices_same("wheel", key))
    {
        status = value_in_range(pool, pan ? "pan" : "wheel", v, INT32_MIN, INT32_MAX, &number);
        for (int64_t left = number - (pan ? devices.tablet_pan : devices.tablet_wheel); status == VALUE_OK && left;)
        {
            const int16_t step = (int16_t)devices_step(&left);
            devices_wheel_event(&(event_wheel_t){.wheel = pan ? 0 : step, .pan = pan ? step : 0});
        }
        return status;
    }

    /* The pointer, which is where it was, with the buttons that are its own. */
    tablet_contact_t c = tablet_contact(0);
    c.flags = devices_touches(&c) ? 0 : (uint8_t)(c.flags & TABLET_FLAG_BUTTONS & ~devices.mouse_buttons);
    const uint8_t button = devices_button(key);
    const bool y = devices_same("y", key), hover = devices_same("hover", key);
    bool on;
    if (y || devices_same("x", key))
    {
        status = value_in_range(pool, y ? "y" : "x", v, INT16_MIN, INT16_MAX, &number);
        *(y ? &c.y : &c.x) = (int16_t)number;
    }
    else if (button || hover)
    {
        status = devices_flag(pool, v, &on);
        devices_bit(&c.flags, button, on);
    }
    else
        return devices_no(pool, "tablet", key);
    if (status != VALUE_OK)
        return status;
    if (hover && !on)
    {
        tablet_host_mouse_gone();
        event_tablet(&(event_tablet_t){0});
        return VALUE_OK;
    }
    c.flags |= TABLET_FLAG_HOVER;
    event_tablet(&(event_tablet_t){.n = 1, .host_cursor = true, .at = {c}});
    return VALUE_OK;
}

/* ---------------- words ---------------- */

typedef enum
{
    DEVICES_KEYBOARD,
    DEVICES_PAD,
    DEVICES_MOUSE,
    DEVICES_TABLET,
    DEVICES_COUNT,
} devices_word_t;
static const char *const devices_words[] = {"keyboard", "gamepad", "mouse", "tablet"};

static int devices_find(const char *name, size_t len)
{
    int i = 0;
    while (i < DEVICES_COUNT && (strlen(devices_words[i]) != len || memcmp(devices_words[i], name, len)))
        i++;
    return i;
}

bool devices_word(value_pool_t *pool, const char *name, size_t len, value_t *out)
{
    const int word = devices_find(name, len);
    if (word == DEVICES_COUNT || !out)
        return word != DEVICES_COUNT;
    if (word == DEVICES_PAD)
    {
        value_t *pads = value_alloc(pool, GAMEPAD_PLAYERS * sizeof *pads);
        for (int i = 0; i < GAMEPAD_PLAYERS; i++)
            pads[i] = devices_pad(pool, i);
        *out = value_list(pads, GAMEPAD_PLAYERS);
    }
    else
        *out = word == DEVICES_KEYBOARD ? devices_keyboard(pool)
               : word == DEVICES_MOUSE ? devices_mouse(pool) : devices_tablet(pool);
    return true;
}

bool devices_set(value_pool_t *pool, const expr_part_t *part, const value_t *v, value_status_t *status)
{
    const int word = devices_find(part->name, part->len);
    if (word == DEVICES_COUNT)
        return false;
    const int keys = word == DEVICES_PAD ? 2 : 1;
    int64_t player = 0;
    if (part->count != keys)
        *status = value_fail(pool, VALUE_TYPE, "cannot assign to '%s'", devices_words[word]);
    else if (word != DEVICES_PAD ||
             (*status = value_in_range(pool, "gamepad index", &part->keys[0], 0, GAMEPAD_PLAYERS - 1, &player)) == VALUE_OK)
        *status = word == DEVICES_KEYBOARD ? devices_set_keyboard(pool, &part->keys[0], v)
                  : word == DEVICES_PAD ? devices_set_pad(pool, (int)player, &part->keys[1], v)
                  : word == DEVICES_MOUSE ? devices_set_mouse(pool, &part->keys[0], v)
                                          : devices_set_tablet(pool, &part->keys[0], v);
    return true;
}

/* ---------------- the window's devices ---------------- */

bool devices_tap(const evq_msg_t *m)
{
    if (m->kind == EVQ_MOUSE)
        devices_mouse_event(m->body);
    else if (m->kind == EVQ_WHEEL)
        devices_wheel_event(m->body);
    else
        return m->kind == EVQ_GAMEPADS && devices.pads_were;
    return true;
}

void devices_reset(void)
{
    memset(&devices, 0, sizeof devices);
    devices.pads = (event_gamepads_t){.n = GAMEPAD_PLAYERS, .opened = true, .fixed = true};
}
