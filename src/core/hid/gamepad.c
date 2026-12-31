/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/hid/hid.h"
#include "core/hid/gamepad.h"
#include "core/sys/event.h"
#include "core/sys/debug_log.h"
#include "core/sys/xram.h"
#include "machine.h"
#include <string.h>

/* One player's XRAM report block. The dpad byte's low bits are directions,
 * bit 0 up, bit 1 down, bit 2 left and bit 3 right. Its high bits are the
 * features: 0x30 is the GAMEPAD_TYPE_ of the face button labels, 0x40 is set
 * when both analog sticks are present, and 0x80 is set while a gamepad is
 * connected. */
typedef struct
{
    uint8_t dpad;    // dpad (0x0F) and feature (0xF0) bits
    uint8_t sticks;  // left (0x0F) and right (0xF0) sticks
    uint8_t button0;
    uint8_t button1;
    int8_t lx;
    int8_t ly;
    int8_t rx;
    int8_t ry;
    uint8_t lt;
    uint8_t rt;
} gamepad_xram_t;


/* The deadzone is only used to derive a digital direction or button press from
 * an analog reading, so it can be generous enough for worn sticks rather than
 * as tight as a first-person shooter wants. */
#define GAMEPAD_DEADZONE 32

static uint16_t gamepad_xram;

/* Each player's block as it stands, so that a change to one field leaves the
 * rest of the report alone. */
static gamepad_xram_t gamepad_reports[GAMEPAD_MAX_PLAYERS];

/* The controllers plugged in, each at a seat of its own, which is its id to
 * the controllers' events (core/sys/event.h) less one; the events give each
 * its player. And what each last said, which a press of an Xbox One's home
 * button, outside its reports, says again. */
static gamepad_connection_t gamepad_connections[GAMEPAD_MAX_PLAYERS];
static gamepad_host_t gamepad_last[GAMEPAD_MAX_PLAYERS];

/* An address that would put the reports past the end of XRAM would have the
 * next publish write past it. */
static bool gamepad_xram_check(sst_cursor_t *c)
{
    if (gamepad_xram > 0x10000 - sizeof gamepad_reports &&
        gamepad_xram != 0xFFFF)
        return sst_refuse(c, "gamepad block past the end of XRAM");
    return true;
}

/* A report stands on its own, because a host that decodes its own controller
 * writes the feature bits straight into one rather than keeping a connection
 * to read them from. The connections describe what is plugged in now, which
 * the host announces again after a load. */
#define GAMEPAD_REPORT_ROWS(Y, r)                           \
    Y(U8, r.dpad) Y(U8, r.sticks) Y(U8, r.button0)          \
    Y(U8, r.button1) Y(U8, r.lx) Y(U8, r.ly) Y(U8, r.rx)    \
    Y(U8, r.ry) Y(U8, r.lt) Y(U8, r.rt)
#define GAMEPAD_SST(X)                                      \
    X(U16, gamepad_xram)                                    \
    X(STRUCTS, gamepad_reports, GAMEPAD_REPORT_ROWS)        \
    X(VALIDATE, gamepad_xram_check)                         \
    X(SKIP, gamepad_connections)                            \
    X(SKIP, gamepad_last)
SST_TABLE(gamepad, GAMEPAD_SST)

static inline void gamepad_swap_buttons(gamepad_connection_t *conn, int b0, int b1)
{
    uint16_t temp = conn->button_offsets[b0];
    conn->button_offsets[b0] = conn->button_offsets[b1];
    conn->button_offsets[b1] = temp;
}

// The USB gamepads that came with the PlayStation Classic.
static void gamepad_remap_playstation_classic(
    gamepad_connection_t *conn, uint16_t vendor_id, uint16_t product_id)
{
    if (vendor_id != 0x054C || product_id != 0x0CDA)
        return;
    RP6502_LOG(hid, DEBUG, "Playstation Classic remap: vid=0x%04X, pid=0x%04X", vendor_id, product_id);
    conn->features = GAMEPAD_FEAT_TYPE(GAMEPAD_TYPE_PLAYSTATION);
    // Its HID buttons are Triangle, Circle, Cross, Square, L2, R2, L1, R1, Select, Start.
    gamepad_swap_buttons(conn, 0, 2);
    gamepad_swap_buttons(conn, 2, 4);
    gamepad_swap_buttons(conn, 2, 8);
    gamepad_swap_buttons(conn, 2, 10);
    gamepad_swap_buttons(conn, 5, 9);
    gamepad_swap_buttons(conn, 5, 11);
}

/* The 8BitDo M30 is a Sega-style gamepad whose wired DInput mode reports
 * buttons unlike any other 8BitDo device. Its L1, R1, L2 and R2 differ between
 * XInput and DInput and are left as they arrive. */
static void gamepad_remap_8bitdo_m30(
    gamepad_connection_t *conn, uint16_t vendor_id, uint16_t product_id)
{
    if (vendor_id != 0x2DC8 || product_id != 0x5006)
        return;
    RP6502_LOG(hid, DEBUG, "8BitDo M30 remap: vid=0x%04X, pid=0x%04X", vendor_id, product_id);
    /* The M30's analog triggers read reversed, so its trigger fields are
     * dropped and its L2 and R2 buttons stand in for them. */
    conn->rx_size = 0;
    conn->ry_size = 0;
    // The M30 reports home on button 2.
    gamepad_swap_buttons(conn, 2, GAMEPAD_HOME_BUTTON);
}

/* Wired Switch pads number their buttons Y, B, A, X, L, R, ZL, ZR, Minus,
 * Plus, L3, R3, Home and Capture. */
static void gamepad_remap_switch_wired(
    gamepad_connection_t *conn, uint16_t vendor_id, uint16_t product_id)
{
    switch ((uint32_t)vendor_id << 16 | product_id)
    {
    case 0x0E6F0180: // PDP Faceoff Wired Pro Controller
    case 0x0E6F0181: // PDP Faceoff Deluxe Wired Pro Controller
    case 0x0E6F0184: // PDP Faceoff Wired Deluxe+ Audio Controller
    case 0x0E6F0187: // PDP Rock Candy Wired Controller
    case 0x0E6F0188: // PDP Afterglow Wired Deluxe+ Audio Controller
    case 0x0E6F018B: // PDP Afterglow Wave Wired Controller
    case 0x0F0D0092: // HORI Pokken Tournament DX Pro Pad
    case 0x0F0D00C1: // HORIPAD for Nintendo Switch
    case 0x20D6A713: // PowerA Super Mario Controller
    case 0x20D6A714: // PowerA Spectra Controller
    case 0x20D6A716: // PowerA Fusion Pro Controller
    case 0x20D6A718: // PowerA Nano Wired Controller
        break;
    default:
        return;
    }
    RP6502_LOG(hid, DEBUG, "Switch wired remap: vid=0x%04X, pid=0x%04X", vendor_id, product_id);
    conn->features = GAMEPAD_FEAT_TYPE(GAMEPAD_TYPE_EASTERN);
    // The pad's button number for each report slot, 0 for none.
    static const uint8_t buttons[16] = {3, 2, 0, 4, 1, 0, 5, 6, 7, 8, 9, 10, 13, 11, 12, 0};
    uint16_t offsets[16];
    memcpy(offsets, conn->button_offsets, sizeof(offsets));
    for (int i = 0; i < 16; i++)
        conn->button_offsets[i] = buttons[i] ? offsets[buttons[i] - 1] : 0xFFFF;
}

static bool gamepad_is_sony_ds4(uint16_t vendor_id, uint16_t product_id)
{
    if (vendor_id == 0x054C) // Sony Interactive Entertainment
    {
        switch (product_id)
        {
        case 0x05C4: // DualShock 4 (1st gen)
        case 0x09CC: // DualShock 4 (2nd gen)
        case 0x0BA0: // DualShock 4 USB receiver
        case 0x0DAE: // DualShock 4 (special edition variant)
        case 0x0D9A: // DualShock 4 (Japan region, special edition)
        case 0x0E04: // DualShock 4 (rare, but reported)
            return true;
        }
    }
    if (vendor_id == 0x0C12) // Zeroplus/Cirka
    {
        switch (product_id)
        {
        case 0x1E1A: // Cirka Wired
        case 0x0E10: // Zeroplus PS4 compatible
        case 0x0E20: // Zeroplus PS4 compatible
            return true;
        }
    }
    if (vendor_id == 0x0F0D) // Hori
    {
        switch (product_id)
        {
        case 0x0055: // Hori PS4 Mini Wired Gamepad
        case 0x005E: // Hori PS4 Mini Wired Gamepad
        case 0x00D9: // Hori PS4 Fighting Stick Mini
        case 0x00EE: // Hori PS4 Fighting Commander
        case 0x00F7: // Hori PS4 Mini Gamepad
            return true;
        }
    }
    return false;
}

static bool gamepad_is_sony_ds5(uint16_t vendor_id, uint16_t product_id)
{
    if (vendor_id == 0x054C) // Sony Interactive Entertainment
    {
        switch (product_id)
        {
        case 0x0CE6: // DualSense
        case 0x0DF2: // DualSense Edge
        case 0x0E5C: // DualSense (special edition Spider-Man 2)
        case 0x0E8A: // DualSense (special edition FF16)
        case 0x0E9A: // DualSense (special edition LeBron James)
        case 0x0E6F: // DualSense (special edition Gray Camouflage)
        case 0x0E9C: // DualSense (special edition Volcanic Red)
        case 0x0EA6: // DualSense (special edition Sterling Silver)
        case 0x0EBA: // DualSense (special edition Cobalt Blue)
        case 0x0ED0: // DualSense (special edition Midnight Black V2)
            return true;
        }
    }
    if (vendor_id == 0x0F0D) // Hori (third-party DualSense compatible)
    {
        switch (product_id)
        {
        case 0x0184: // Hori DualSense compatible (Onyx Plus, etc)
        case 0x019C: // Hori Fighting Commander OCTA for PS5
        case 0x01A0: // Hori Fighting Stick α for PS5
            return true;
        }
    }
    return false;
}

bool gamepad_is_sony(uint16_t vendor_id, uint16_t product_id)
{
    return gamepad_is_sony_ds4(vendor_id, product_id) ||
           gamepad_is_sony_ds5(vendor_id, product_id);
}

// The DualShock 4's own report descriptor is not usable, so its report is
// laid out here instead.
static const gamepad_connection_t gamepad_desc_sony_ds4 = {
    .valid = true,
    .x_absolute = true,
    .features = GAMEPAD_FEAT_TYPE(GAMEPAD_TYPE_PLAYSTATION),
    .report_id = 1,
    .x_offset = 0 * 8, // left stick X
    .x_size = 8,
    .x_min = 0,
    .x_max = 255,
    .y_offset = 1 * 8, // left stick Y
    .y_size = 8,
    .y_min = 0,
    .y_max = 255,
    .z_offset = 2 * 8, // right stick X
    .z_size = 8,
    .z_min = 0,
    .z_max = 255,
    .rz_offset = 3 * 8, // right stick Y
    .rz_size = 8,
    .rz_min = 0,
    .rz_max = 255,
    .rx_offset = 7 * 8, // L2 trigger
    .rx_size = 8,
    .rx_min = 0,
    .rx_max = 255,
    .ry_offset = 8 * 8, // R2 trigger
    .ry_size = 8,
    .ry_min = 0,
    .ry_max = 255,
    .hat_offset = 4 * 8, // D-pad
    .hat_size = 4,
    .hat_min = 0,
    .hat_max = 7,
    .button_offsets = {
        // X, Circle, Unused, Square, Triangle, Unused, L1, R1
        37, 38, 0xFFFF, 36, 39, 0xFFFF, 40, 41,
        // L2, R2, Share, Options, PS, L3, R3, Touchpad
        42, 43, 44, 45, 48, 46, 47, 49,
        // Hat buttons computed from HID hat
        0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}};

// The DualSense's own report descriptor is not usable either.
static const gamepad_connection_t gamepad_desc_sony_ds5 = {
    .valid = true,
    .x_absolute = true,
    .features = GAMEPAD_FEAT_TYPE(GAMEPAD_TYPE_PLAYSTATION),
    .report_id = 1,
    .x_offset = 0 * 8, // left stick X
    .x_size = 8,
    .x_min = 0,
    .x_max = 255,
    .y_offset = 1 * 8, // left stick Y
    .y_size = 8,
    .y_min = 0,
    .y_max = 255,
    .z_offset = 2 * 8, // right stick X
    .z_size = 8,
    .z_min = 0,
    .z_max = 255,
    .rz_offset = 3 * 8, // right stick Y
    .rz_size = 8,
    .rz_min = 0,
    .rz_max = 255,
    .rx_offset = 4 * 8, // L2 trigger
    .rx_size = 8,
    .rx_min = 0,
    .rx_max = 255,
    .ry_offset = 5 * 8, // R2 trigger
    .ry_size = 8,
    .ry_min = 0,
    .ry_max = 255,
    .hat_offset = 7 * 8, // D-pad
    .hat_size = 4,
    .hat_min = 0,
    .hat_max = 7,
    .button_offsets = {
        // Cross, Circle, Edge right paddle, Square, Triangle, Edge left paddle, L1, R1
        61, 62, 79, 60, 63, 78, 64, 65,
        // L2, R2, Create, Options, PS, L3, R3, Touchpad
        66, 67, 68, 69, 72, 70, 71, 73,
        // Hat buttons computed from HID hat
        0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}};

static void gamepad_distill(
    gamepad_connection_t *conn, const gamepad_connection_t *desc,
    uint16_t vendor_id, uint16_t product_id, uint8_t button_type)
{
    conn->valid = false;

    // A Sony controller's own descriptor, where it sends one, is discarded.
    if (gamepad_is_sony_ds4(vendor_id, product_id))
    {
        *conn = gamepad_desc_sony_ds4;
        conn->led_type = GAMEPAD_LED_DS4;
        RP6502_LOG(hid, DEBUG, "Detected Sony DS4 gamepad, using pre-computed descriptor");
    }
    else if (gamepad_is_sony_ds5(vendor_id, product_id))
    {
        *conn = gamepad_desc_sony_ds5;
        conn->led_type = GAMEPAD_LED_DS5;
        RP6502_LOG(hid, DEBUG, "Detected Sony DS5 gamepad, using pre-computed descriptor");
    }
    else
    {
        *conn = *desc;

        gamepad_remap_8bitdo_m30(conn, vendor_id, product_id);
        gamepad_remap_playstation_classic(conn, vendor_id, product_id);
        gamepad_remap_switch_wired(conn, vendor_id, product_id);
    }

    if (!conn->valid)
    {
        RP6502_LOG(hid, ERROR, "descriptor not a gamepad");
        return;
    }

    /* A device recognized by its ids has already set its type; otherwise the
     * transport's claim stands, which is GAMEPAD_TYPE_UNKNOWN for generic
     * HID. */
    if (!(conn->features & GAMEPAD_FEAT_TYPE_MASK))
        conn->features |= GAMEPAD_FEAT_TYPE(button_type);
    // The sticks bit means both sticks, so all four axes have to be there.
    if (conn->x_size && conn->y_size && conn->z_size && conn->rz_size)
        conn->features |= GAMEPAD_FEAT_STICKS;
    conn->features |= GAMEPAD_FEAT_CONNECTED;
}

static uint8_t HOST_IN_RAM_FUNC gamepad_encode_stick(int8_t x, int8_t y)
{
    if (x >= -GAMEPAD_DEADZONE && x <= GAMEPAD_DEADZONE &&
        y >= -GAMEPAD_DEADZONE && y <= GAMEPAD_DEADZONE)
        return 0;

    int16_t abs_x = (x < 0) ? -x : x;
    int16_t abs_y = (y < 0) ? -y : y;

    // An axis at twice the other reads as that cardinal direction alone.
    if (abs_y >= (abs_x * 2))
        return (y < 0) ? 1 : 2;
    if (abs_x >= (abs_y * 2))
        return (x < 0) ? 4 : 8;

    uint8_t result = 0;
    if (y < 0)
        result |= 1;
    else
        result |= 2;
    if (x < 0)
        result |= 4;
    else
        result |= 8;

    return result;
}

/* A report of a controller at a seat, in the units of the controllers'
 * events: the block's own encoding of the sticks and of the triggers'
 * buttons is gamepad_host_report's, as it is for every host. */
static void HOST_IN_RAM_FUNC gamepad_parse(int seat, uint8_t const *data, uint16_t report_len)
{
    const gamepad_connection_t *conn = &gamepad_connections[seat];
    gamepad_host_t *pad = &gamepad_last[seat];
    memset(pad, 0, sizeof *pad);
    pad->id = (uint64_t)seat + 1;
    pad->type = (uint8_t)((conn->features & GAMEPAD_FEAT_TYPE_MASK) >> 4);
    pad->sticks = conn->features & GAMEPAD_FEAT_STICKS;
    // A controller just plugged in has said nothing yet.
    if (report_len == 0)
        return;

    if (conn->x_size > 0)
    {
        uint32_t raw_x = hid_extract_bits(data, report_len, conn->x_offset, conn->x_size);
        pad->lx = hid_scale_analog_signed(raw_x, conn->x_size, conn->x_min, conn->x_max);
    }
    if (conn->y_size > 0)
    {
        uint32_t raw_y = hid_extract_bits(data, report_len, conn->y_offset, conn->y_size);
        pad->ly = hid_scale_analog_signed(raw_y, conn->y_size, conn->y_min, conn->y_max);
    }
    if (conn->z_size > 0)
    {
        uint32_t raw_z = hid_extract_bits(data, report_len, conn->z_offset, conn->z_size);
        pad->rx = hid_scale_analog_signed(raw_z, conn->z_size, conn->z_min, conn->z_max);
    }
    if (conn->rz_size > 0)
    {
        uint32_t raw_rz = hid_extract_bits(data, report_len, conn->rz_offset, conn->rz_size);
        pad->ry = hid_scale_analog_signed(raw_rz, conn->rz_size, conn->rz_min, conn->rz_max);
    }

    if (conn->rx_size > 0)
    {
        uint32_t raw_rx = hid_extract_bits(data, report_len, conn->rx_offset, conn->rx_size);
        pad->lt = hid_scale_analog(raw_rx, conn->rx_size, conn->rx_min, conn->rx_max);
    }
    if (conn->ry_size > 0)
    {
        uint32_t raw_ry = hid_extract_bits(data, report_len, conn->ry_offset, conn->ry_size);
        pad->rt = hid_scale_analog(raw_ry, conn->ry_size, conn->ry_min, conn->ry_max);
    }

    uint32_t buttons = 0;
    for (int i = 0; i < GAMEPAD_MAX_BUTTONS; i++)
    {
        if (conn->button_offsets[i] == 0xFFFF)
            continue;
        if (hid_extract_bits(data, report_len, conn->button_offsets[i], 1))
            buttons |= (1UL << i);
    }
    pad->button0 = buttons & 0xFF;
    pad->button1 = (buttons & 0xFF00) >> 8;

    if (conn->hat_size == 4 && conn->hat_max - conn->hat_min == 7)
    {
        // A HID hat runs clockwise from north; these are the direction bits.
        static const uint8_t HOST_IN_RAM hat_to_gamepad[] = {1, 9, 8, 10, 2, 6, 4, 5};
        uint32_t raw_hat = hid_extract_bits(data, report_len, conn->hat_offset, conn->hat_size);
        unsigned index = raw_hat - conn->hat_min;
        if (index < 8)
            pad->dpad = hat_to_gamepad[index];
    }
    else
    {
        // An Xbox-style pad declares four discrete dpad buttons, 16 to 19.
        pad->dpad = (buttons & 0xF0000) >> 16;
    }

    if (conn->home_pressed)
        pad->button1 |= (1 << (GAMEPAD_HOME_BUTTON - 8));
}

void HOST_IN_FLASH_FUNC gamepad_init(void)
{
    gamepad_stop();
}

void gamepad_stop(void)
{
    gamepad_xram = 0xFFFF;
}

static void HOST_IN_RAM_FUNC gamepad_publish(int player)
{
    if (gamepad_xram == 0xFFFF)
        return;
    memcpy((uint8_t *)&xram[gamepad_xram + player * (sizeof(gamepad_xram_t))],
           &gamepad_reports[player], sizeof(gamepad_xram_t));
}

/* The seat of the controller the events made a player, or -1. */
static int HOST_IN_RAM_FUNC gamepad_seat_of_player(int player)
{
    for (int seat = 0; seat < GAMEPAD_MAX_PLAYERS; seat++)
        if (gamepad_connections[seat].valid && event_gamepad_player((uint64_t)seat + 1) == player)
            return seat;
    return -1;
}

/* A report of nothing but a plugged controller's feature bits, published when
 * the block moves, as a program's mapping blanks it until the next report. */
static void gamepad_reset_xram(int player)
{
    memset(&gamepad_reports[player], 0, sizeof gamepad_reports[player]);
    const int seat = gamepad_seat_of_player(player);
    if (seat >= 0)
        gamepad_reports[player].dpad = gamepad_connections[seat].features;
    gamepad_publish(player);
}

bool HOST_IN_FLASH_FUNC gamepad_xreg(uint16_t word)
{
    bool mapped = word <= 0x10000 - sizeof(gamepad_xram_t) * GAMEPAD_MAX_PLAYERS;
    gamepad_xram = mapped ? word : 0xFFFF;
    for (int i = 0; i < GAMEPAD_MAX_PLAYERS; i++)
        gamepad_reset_xram(i);
    return mapped || word == 0xFFFF;
}

bool gamepad_mount(int slot, const gamepad_connection_t *desc,
                   uint16_t vendor_id, uint16_t product_id,
                   uint8_t button_type)
{
    /* A Sony controller is recognized by its ids alone, because the descriptor
     * it offers is wrong. Anything else has to have been read as a gamepad
     * already. */
    if (!desc->valid && !gamepad_is_sony(vendor_id, product_id))
        return false;

    int seat = -1;
    for (int i = 0; i < GAMEPAD_MAX_PLAYERS && seat < 0; i++)
        if (!gamepad_connections[i].valid)
            seat = i;
    if (seat < 0)
    {
        RP6502_LOG(hid, ERROR, "no available gamepad slots, max players reached");
        return false;
    }

    gamepad_connection_t *conn = &gamepad_connections[seat];
    gamepad_distill(conn, desc, vendor_id, product_id, button_type);
    if (!conn->valid)
        return false;
    conn->slot = slot;
    /* Plugged in, it is a player at once, with nothing pressed. */
    gamepad_parse(seat, NULL, 0);
    event_gamepad(&gamepad_last[seat]);
    RP6502_LOG(hid, INFO, "mounted gamepad player %d", event_gamepad_player((uint64_t)seat + 1));
    return true;
}

static int HOST_IN_RAM_FUNC gamepad_seat(int slot)
{
    for (int i = 0; i < GAMEPAD_MAX_PLAYERS; i++)
        if (gamepad_connections[i].slot == slot && gamepad_connections[i].valid)
            return i;
    return -1;
}

int HOST_IN_RAM_FUNC gamepad_get_player_num(int slot)
{
    const int seat = gamepad_seat(slot);
    return seat < 0 ? -1 : event_gamepad_player((uint64_t)seat + 1);
}

bool gamepad_umount(int slot)
{
    const int seat = gamepad_seat(slot);
    if (seat < 0)
        return false;
    gamepad_connections[seat].valid = false;
    event_gamepad_gone((uint64_t)seat + 1);
    return true;
}

void HOST_IN_RAM_FUNC gamepad_report(int slot, uint8_t const *data, uint16_t len)
{
    const int seat = gamepad_seat(slot);
    if (seat < 0)
        return;
    gamepad_connection_t *conn = &gamepad_connections[seat];

    const uint8_t *report_data = data;
    uint16_t report_data_len = len;
    if (conn->report_id != 0)
    {
        if (len == 0 || data[0] != conn->report_id)
            return;
        report_data = &data[1];
        report_data_len = len - 1;
    }

    gamepad_parse(seat, report_data, report_data_len);
    event_gamepad(&gamepad_last[seat]);
}

void HOST_IN_RAM_FUNC gamepad_home_button(int slot, bool pressed)
{
    const int seat = gamepad_seat(slot);
    if (seat < 0)
        return;
    gamepad_connections[seat].home_pressed = pressed;
    const uint8_t home = 1 << (GAMEPAD_HOME_BUTTON - 8);
    if (pressed)
        gamepad_last[seat].button1 |= home;
    else
        gamepad_last[seat].button1 &= (uint8_t)~home;
    event_gamepad(&gamepad_last[seat]);
}

_Static_assert(GAMEPAD_LED_REPORT_MAX >= 47, "GAMEPAD_LED_REPORT_MAX too small for DS5");
_Static_assert(GAMEPAD_LED_REPORT_MAX >= 31, "GAMEPAD_LED_REPORT_MAX too small for DS4");
bool gamepad_build_led_report(int slot, uint8_t buf[GAMEPAD_LED_REPORT_MAX],
                              uint8_t *report_id, uint16_t *report_len)
{
    const int seat = gamepad_seat(slot);
    const int player = gamepad_get_player_num(slot);
    if (player < 0)
        return false;

    gamepad_connection_t *conn = &gamepad_connections[seat];

    // Player indicator colors: Blue, Red, Green, Pink
    static const uint8_t player_colors[][3] = {
        {0x00, 0x00, 0x40},
        {0x40, 0x00, 0x00},
        {0x00, 0x40, 0x00},
        {0x20, 0x00, 0x20},
    };

    switch (conn->led_type)
    {
    case GAMEPAD_LED_DS5:
    {
        /* The DualSense has five player LEDs and a lightbar. The patterns
         * light the centre for player 1, the inner pair for player 2, three
         * for player 3 and four for player 4. */
        static const uint8_t ds5_player_leds[] = {0x04, 0x0A, 0x15, 0x1B};
        memset(buf, 0, 47);
        buf[1] = 0x14;                      // valid_flag1: player LEDs (0x10) + lightbar (0x04)
        buf[38] = 0x02;                     // valid_flag2: lightbar setup
        buf[43] = ds5_player_leds[player];  // player LED pattern
        buf[44] = player_colors[player][0]; // R
        buf[45] = player_colors[player][1]; // G
        buf[46] = player_colors[player][2]; // B
        *report_id = 2;
        *report_len = 47;
        return true;
    }
    case GAMEPAD_LED_DS4:
    {
        // The DualShock 4 shows the player in its lightbar colour alone.
        memset(buf, 0, 31);
        buf[0] = 0xFF;                     // enable all features
        buf[5] = player_colors[player][0]; // R
        buf[6] = player_colors[player][1]; // G
        buf[7] = player_colors[player][2]; // B
        *report_id = 5;
        *report_len = 31;
        return true;
    }
    default:
        return false;
    }
}

bool gamepad_is_mapped(void)
{
    return gamepad_xram != 0xFFFF;
}

static bool gamepad_button_loc(gamepad_button_t button, int *field, uint8_t *mask)
{
    enum { GAMEPAD_F_DPAD, GAMEPAD_F_BUTTON0, GAMEPAD_F_BUTTON1 };
    switch (button)
    {
    case GAMEPAD_BTN_DPAD_UP:    *field = GAMEPAD_F_DPAD;    *mask = 0x01; return true;
    case GAMEPAD_BTN_DPAD_DOWN:  *field = GAMEPAD_F_DPAD;    *mask = 0x02; return true;
    case GAMEPAD_BTN_DPAD_LEFT:  *field = GAMEPAD_F_DPAD;    *mask = 0x04; return true;
    case GAMEPAD_BTN_DPAD_RIGHT: *field = GAMEPAD_F_DPAD;    *mask = 0x08; return true;
    case GAMEPAD_BTN_A:          *field = GAMEPAD_F_BUTTON0; *mask = 0x01; return true;
    case GAMEPAD_BTN_B:          *field = GAMEPAD_F_BUTTON0; *mask = 0x02; return true;
    case GAMEPAD_BTN_C:          *field = GAMEPAD_F_BUTTON0; *mask = 0x04; return true;
    case GAMEPAD_BTN_X:          *field = GAMEPAD_F_BUTTON0; *mask = 0x08; return true;
    case GAMEPAD_BTN_Y:          *field = GAMEPAD_F_BUTTON0; *mask = 0x10; return true;
    case GAMEPAD_BTN_Z:          *field = GAMEPAD_F_BUTTON0; *mask = 0x20; return true;
    case GAMEPAD_BTN_L1:         *field = GAMEPAD_F_BUTTON0; *mask = 0x40; return true;
    case GAMEPAD_BTN_R1:         *field = GAMEPAD_F_BUTTON0; *mask = 0x80; return true;
    case GAMEPAD_BTN_L2:         *field = GAMEPAD_F_BUTTON1; *mask = 0x01; return true;
    case GAMEPAD_BTN_R2:         *field = GAMEPAD_F_BUTTON1; *mask = 0x02; return true;
    case GAMEPAD_BTN_SELECT:     *field = GAMEPAD_F_BUTTON1; *mask = 0x04; return true;
    case GAMEPAD_BTN_START:      *field = GAMEPAD_F_BUTTON1; *mask = 0x08; return true;
    case GAMEPAD_BTN_HOME:       *field = GAMEPAD_F_BUTTON1; *mask = 0x10; return true;
    case GAMEPAD_BTN_L3:         *field = GAMEPAD_F_BUTTON1; *mask = 0x20; return true;
    case GAMEPAD_BTN_R3:         *field = GAMEPAD_F_BUTTON1; *mask = 0x40; return true;
    }
    return false;
}

void gamepad_button_apply(gamepad_button_t button, bool down,
                          uint8_t *dpad, uint8_t *button0, uint8_t *button1)
{
    int field;
    uint8_t mask;
    if (!gamepad_button_loc(button, &field, &mask))
        return;
    uint8_t *target = field == 0 ? dpad : field == 1 ? button0 : button1;
    if (down)
        *target |= mask;
    else
        *target &= (uint8_t)~mask;
}

bool gamepad_button_down(gamepad_button_t button, const gamepad_state_t *state)
{
    int field;
    uint8_t mask;
    if (!gamepad_button_loc(button, &field, &mask))
        return false;
    return (field == 0 ? state->dpad : field == 1 ? state->button0 : state->button1) & mask;
}

gamepad_state_t gamepad_state(int player)
{
    const gamepad_xram_t *report = &gamepad_reports[player];
    return (gamepad_state_t){
        .dpad = report->dpad, .button0 = report->button0, .button1 = report->button1,
        .lx = report->lx, .ly = report->ly, .rx = report->rx, .ry = report->ry,
        .lt = report->lt, .rt = report->rt};
}

void HOST_IN_RAM_FUNC gamepad_connect(int player, bool connected, uint8_t type, bool sticks)
{
    if (player < 0 || player >= GAMEPAD_PLAYERS)
        return;
    gamepad_xram_t *report = &gamepad_reports[player];
    if (connected)
        report->dpad = (uint8_t)((report->dpad & 0x0F) | GAMEPAD_FEAT_CONNECTED |
                                 GAMEPAD_FEAT_TYPE(type) | (sticks ? GAMEPAD_FEAT_STICKS : 0));
    else
        memset(report, 0, sizeof(*report)); // a blank record is unplugged
    gamepad_publish(player);
}

void gamepad_hid_set(int player, gamepad_button_t button, bool down)
{
    if (player < 0 || player >= GAMEPAD_PLAYERS)
        return;
    gamepad_xram_t *report = &gamepad_reports[player];
    uint8_t dpad = report->dpad & 0x0F;
    gamepad_button_apply(button, down, &dpad, &report->button0, &report->button1);
    report->dpad = (uint8_t)((report->dpad & 0xF0) | (dpad & 0x0F));
    gamepad_publish(player);
}

void HOST_IN_RAM_FUNC gamepad_host_report(int player, uint8_t dpad, uint8_t button0, uint8_t button1,
                         int lx, int ly, int rx, int ry, int lt, int rt)
{
    if (player < 0 || player >= GAMEPAD_PLAYERS)
        return;
    gamepad_xram_t *report = &gamepad_reports[player];

    // The triggers and their buttons imply each other, as in a parsed report.
    if ((button1 & 0x01) && lt == 0)
        lt = 255;
    if ((button1 & 0x02) && rt == 0)
        rt = 255;
    if (lt > GAMEPAD_DEADZONE)
        button1 |= 0x01;
    if (rt > GAMEPAD_DEADZONE)
        button1 |= 0x02;

    report->dpad = (uint8_t)((report->dpad & 0xF0) | (dpad & 0x0F));
    report->button0 = button0;
    report->button1 = button1;
    report->lx = (int8_t)lx;
    report->ly = (int8_t)ly;
    report->rx = (int8_t)rx;
    report->ry = (int8_t)ry;
    report->lt = (uint8_t)lt;
    report->rt = (uint8_t)rt;
    report->sticks = (uint8_t)(gamepad_encode_stick(report->lx, report->ly) |
                               (gamepad_encode_stick(report->rx, report->ry) << 4));
    gamepad_publish(player);
}
