/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* Main's keyboard, mouse and joysticks, as hps_io gives them to the core
 * and mister_core keeps them in the host window, sw/bridge.h, and what the
 * core tells Main of its OSD, hps_io's status_menumask. The keyboard
 * and the mouse are USB devices to the HID drivers, each with a connection
 * written here as a descriptor would give it, so the layouts, dead keys and
 * key repeat are core/hid's. A joystick is no USB device: each of hps_io's
 * four is its player, as the Pocket's ports are. The savestate hotkeys
 * are taken here, before the HID drivers see them (hps_hotkey). */

#include "hps.h"
#include "bridge.h"
#include "ss.h"

#include "core/hid/hid.h"
#include "core/hid/keyboard.h"
#include "core/hid/mouse.h"
#include "core/hid/ps2.h"
#include "core/hid/usage.h"
#include "core/sys/event.h"
#include "core/sys/sst.h"

#include <stdint.h>
#include <string.h>

/* The keyboard's report is a bitmap of every usage, which a key from Main
 * changes one bit of. */
static const keyboard_connection_t hps_keyboard_desc = {
    .valid = true,
    .runs = {{.bit_pos = 0, .usage_min = 0, .count = 256}}};

/* {buttons, wheel, X, Y}, the movements 16 bits each, little endian. */
static const mouse_connection_t hps_mouse_desc = {
    .valid = true,
    .button_offsets = {0, 1, 2, 3, 4, 5, 6, 7},
    .x_relative = true,
    .wheel_offset = 8, .wheel_size = 8,
    .x_offset = 2 * 8, .x_size = 16,
    .y_offset = 4 * 8, .y_size = 16};

static int8_t hps_keyboard_slot, hps_mouse_slot;
static uint8_t hps_keys[32];

/* The mouse's sums as they were last told. */
static uint32_t hps_mouse_xy, hps_mouse_wb;

/* The joysticks' registers as they were last told, JOY_BUTTONS, JOY_STICKS
 * and JOY_TRIG for each player, which hps_refresh forgets so that they are
 * told again. Bit n of hps_seen is set once player n has sent anything, and
 * bit 4 + n once its right stick has moved. */
#define HPS_PAD_REGS 3
static uint32_t hps_pads[JOY_PLAYERS][HPS_PAD_REGS];
static uint8_t hps_seen;
static bool hps_pads_stale;

#define HPS_SST(X)                                                          \
    X(SKIP, hps_keyboard_slot, "the host's devices, which it mounts again") \
    X(SKIP, hps_mouse_slot, "the host's devices, which it mounts again")    \
    X(SKIP, hps_keys, "the host's keyboard, which it reports again")        \
    X(SKIP, hps_mouse_xy, "the host's mouse, which it reports again")       \
    X(SKIP, hps_mouse_wb, "the host's mouse, which it reports again")       \
    X(SKIP, hps_pads, "the host's controllers, which it reports again")     \
    X(SKIP, hps_seen, "the host's controllers, which it reports again")     \
    X(SKIP, hps_pads_stale, "set by hps_refresh, after a load")
SST_TABLE(hps, HPS_SST)

static void hps_key(uint8_t usage, bool down)
{
    uint8_t *byte = &hps_keys[usage >> 3];
    uint8_t bit = (uint8_t)(1u << (usage & 7));
    if (!(*byte & bit) == !down)
        return;
    *byte ^= bit;
    hid_report(hps_keyboard_slot, hps_keys, sizeof hps_keys);
}

/* The savestate hotkeys (README.md's The OSD): F1 to F4 going down
 * with either Win key held loads slot 1 to 4, and with either Alt held as
 * well saves to it, through sw/ss.h's ss_key. Such an F key is taken: its
 * bit never sets, so its key up, whenever it comes, changes nothing and
 * the program sees neither. Win and Alt reach the program as any key
 * does, and F1 to F4 without Win, Alt or not, are always the program's. */
static bool hps_hotkey(uint8_t usage, bool down)
{
    uint8_t mods = hps_keys[HID_KEY_CONTROL_LEFT >> 3];
    if (!down || usage < HID_KEY_F1 || usage > HID_KEY_F4 ||
        !(mods & (KEYBOARD_MODIFIER_LEFTGUI | KEYBOARD_MODIFIER_RIGHTGUI)))
        return false;
    ss_key((uint32_t)(usage - HID_KEY_F1),
           mods & (KEYBOARD_MODIFIER_LEFTALT | KEYBOARD_MODIFIER_RIGHTALT));
    return true;
}

/* A read of PS2_KEY. hps_io gives Pause a key down and never a key up, so
 * the key goes up as it comes. */
static void hps_key_event(uint32_t event)
{
    uint8_t usage = ps2_set2_usage((uint16_t)(event & 0x1FFu));
    if (!usage || hps_hotkey(usage, event & PS2_KEY_DOWN))
        return;
    hps_key(usage, event & PS2_KEY_DOWN);
    if (usage == HID_KEY_PAUSE)
        hps_key(usage, false);
}

/* What the sums moved by since they were last told. HID's Y is down and
 * its wheel up, the other way from PS/2's. Main sends the mouse's input
 * whether or not one is plugged in, so the mouse is mounted, and the
 * console's pointer shown, only once something comes from it. */
static void hps_mouse(uint32_t xy, uint32_t wb)
{
    if (xy == hps_mouse_xy && wb == hps_mouse_wb)
        return;
    if (hps_mouse_slot < 0)
        hps_mouse_slot = (int8_t)hid_mount(NULL, &hps_mouse_desc, NULL, NULL, 0, 0, 0);
    uint16_t dx = (uint16_t)(xy - hps_mouse_xy);
    uint16_t dy = (uint16_t)((hps_mouse_xy >> 16) - (xy >> 16));
    uint8_t dw = (uint8_t)((hps_mouse_wb >> 16) - (wb >> 16));
    hps_mouse_xy = xy;
    hps_mouse_wb = wb;
    const uint8_t report[6] = {(uint8_t)wb, dw, (uint8_t)dx, (uint8_t)(dx >> 8),
                               (uint8_t)dy, (uint8_t)(dy >> 8)};
    hid_report(hps_mouse_slot, report, sizeof report);
}

/* A player from its registers, or no controller (an id of 0) until it has
 * sent something. Main maps every controller to the SNES's positions,
 * which CONF_STR's J names, so A is east and B south whatever the
 * controller is; what its buttons say is Main's to know and not the
 * core's, so its type is GAMEPAD_TYPE_UNKNOWN. */
static void hps_pad(int player, const uint32_t *regs, gamepad_host_t *pad)
{
    uint32_t j = regs[0], s = regs[1];
    if (j | s | regs[2])
        hps_seen |= (uint8_t)(1u << player);
    if (s >> 16)
        hps_seen |= (uint8_t)(0x10u << player);
    memset(pad, 0, sizeof *pad);
    if (!(hps_seen >> player & 1))
        return;
    pad->id = (uint64_t)player + 1;
    pad->type = GAMEPAD_TYPE_UNKNOWN;
    pad->sticks = hps_seen >> (4 + player) & 1;
    pad->dpad = (uint8_t)((j >> 3 & 0x01) | (j >> 1 & 0x02) |
                          (j << 1 & 0x04) | (j << 3 & 0x08));
    pad->button0 = (uint8_t)((j >> 4 & 0x03) | (j >> 3 & 0x18) | (j >> 2 & 0xC0));
    pad->button1 = (uint8_t)((j >> 12 & 0x03) | (j >> 8 & 0x0C) | (j >> 9 & 0x60));
    pad->lx = (int8_t)s;
    pad->ly = (int8_t)(s >> 8);
    pad->rx = (int8_t)(s >> 16);
    pad->ry = (int8_t)(s >> 24);
    pad->lt = (uint8_t)regs[2];
    pad->rt = (uint8_t)(regs[2] >> 8);
}

/* The players are told together, and only as they change. */
static void hps_pads_tell(const uint32_t regs[JOY_PLAYERS][HPS_PAD_REGS])
{
    if (!hps_pads_stale && !memcmp(hps_pads, regs, sizeof hps_pads))
        return;
    memcpy(hps_pads, regs, sizeof hps_pads);
    hps_pads_stale = false;
    event_gamepads_t pads = {.n = JOY_PLAYERS, .opened = true, .fixed = true};
    for (int player = 0; player < JOY_PLAYERS; player++)
        hps_pad(player, regs[player], &pads.pad[player]);
    event_gamepads(&pads);
}

/* The OSD shows the City of the Region picked: status_menumask bit n for
 * region n, which its City's h<n> prefix names (gen/version.py), and none
 * for Etc/UTC, region 0, which has no City, or for a Region past the
 * list. Main reads the mask again while the OSD is open, so a change of
 * Region changes the City shown at once. */
static void hps_osd(void)
{
    uint32_t region = OSD_REGION(OSD_STATUS);
    OSD_MASK = region && region < MISTER_TZ_REGIONS ? 1u << region : 0;
}

void hps_refresh(void)
{
    hps_pads_stale = true;
}

/* Nothing is held, and nothing has been heard from any player. */
void hps_init(void)
{
    memset(hps_keys, 0, sizeof hps_keys);
    memset(hps_pads, 0, sizeof hps_pads);
    hps_seen = 0;
    hps_keyboard_slot = (int8_t)hid_mount(&hps_keyboard_desc, NULL, NULL, NULL, 0, 0, 0);
    hps_mouse_slot = -1;
    hps_mouse_xy = PS2_MOUSE_XY;
    hps_mouse_wb = PS2_MOUSE_WB;
    hps_pads_stale = true;
}

void hps_task(void)
{
    uint32_t event;
    while ((event = PS2_KEY) & PS2_KEY_VALID)
        hps_key_event(event);
    hps_mouse(PS2_MOUSE_XY, PS2_MOUSE_WB);
    uint32_t regs[JOY_PLAYERS][HPS_PAD_REGS];
    for (int player = 0; player < JOY_PLAYERS; player++)
    {
        regs[player][0] = JOY_BUTTONS(player);
        regs[player][1] = JOY_STICKS(player);
        regs[player][2] = JOY_TRIG(player);
    }
    hps_pads_tell(regs);
    hps_osd();
}
