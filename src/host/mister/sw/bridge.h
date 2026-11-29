/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The MiSTer's side of the soft CPU's map: mister_core's host window. The
 * machine's map is host/fpga/sw/mmio.h.
 *
 * The SDRAM's first 32 MB hold, in this order: the soft CPU's 2 MB, where
 * hps_io's download of boot.rom (ioctl index 0) lands at address 0, so the
 * soft CPU's address is the SDRAM's; and the ROM slot, ROM_MAX bytes from
 * 0x00200000 to the end of the 32 MB, where the OSD's Load ROM (ioctl
 * index 1) lands. ROM_IMG is the slot in the staging store, mmio.h's STAGE,
 * at its bridge address. mister_core has the same two numbers.
 *
 * The window is decoded by bits 17:16 of the address, as the Pocket's is:
 * 0 is the console's UART, 1 what hps_io has from Main (the OSD, the clock,
 * the keyboard, the mouse and the joysticks), 2 the ROM slot, and 3 the
 * register layout version (VER_REG in mmio.h). */

#ifndef _HOST_MISTER_SW_BRIDGE_H_
#define _HOST_MISTER_SW_BRIDGE_H_

#include "host/fpga/sw/mmio.h"

#include <stdint.h>

#define ROM_BRIDGE 0x00200000u
#define ROM_IMG (STAGE + ROM_BRIDGE)
#define ROM_MAX 0x01E00000u

/* The console's UART, 115200 baud 8N1 on the core's UART pins, with no
 * flow control. A write of UART_TX queues its low byte to send, and
 * UART_TX reads 1 while the queue has room for one. A read of UART_RX
 * takes the oldest byte received off the core's queue: bit 8 is set with
 * the byte in bits 7:0, and the read is 0 when none waits. */
#define UART_TX (*(volatile uint32_t *)(uintptr_t)0x80000000u)
#define UART_RX (*(volatile uint32_t *)(uintptr_t)0x80000004u)
#define UART_RX_VALID 0x100u

/* OSD_STATUS is hps_io's status[31:0], the OSD's settings as they are
 * now. Bit 0 is the OSD's reset, which holds the soft CPU in reset, so
 * the firmware never sees it set. */
#define OSD_STATUS (*(volatile const uint32_t *)(uintptr_t)0x80010000u)

/* The first RTC that Main sends after the core loads, held: the local
 * time in BCD, MSM6242B's layout as hps_io's RTC output has it.
 * RTC_TIME is {day of the month, hour, minute, second} and RTC_DATE is
 * {0x40, day of the week, year in the century, month}, each a byte from
 * bit 31 down. RTC_VALID reads 1 once it has arrived, and Main sends it
 * before it lets the core out of reset. */
#define RTC_TIME (*(volatile const uint32_t *)(uintptr_t)0x80010004u)
#define RTC_DATE (*(volatile const uint32_t *)(uintptr_t)0x80010008u)
#define RTC_VALID (*(volatile const uint32_t *)(uintptr_t)0x8001000Cu)

/* The keyboard, hps_io's ps2_key: a key in PS/2 scan code set 2 each time
 * one goes down or up, with no repeats (core/hid/ps2.h has the codes). A
 * read of PS2_KEY takes the oldest of the 16 the core queues: bit 10 is
 * set with the code in bits 8:0, PS2_E0 among them, and bit 9 set for a
 * key that went down; with none waiting, bit 10 is clear and the rest is
 * not a key. A Pause comes as a key down alone, never up. */
#define PS2_KEY (*(volatile uint32_t *)(uintptr_t)0x80010010u)
#define PS2_KEY_VALID 0x400u
#define PS2_KEY_DOWN 0x200u

/* The mouse, hps_io's ps2_mouse and ps2_mouse_ext, as running sums of
 * every movement Main has sent, each 16 bits that wrap, so a read of
 * neither loses nor takes anything. PS2_MOUSE_XY is {Y, X}, Y up
 * positive, and PS2_MOUSE_WB is {wheel, 0, buttons}, the wheel up
 * negative as PS/2 has it, and the buttons as they are now in HID's
 * order: left, right, middle, then back and forward and the three
 * after. */
#define PS2_MOUSE_XY (*(volatile const uint32_t *)(uintptr_t)0x80010014u)
#define PS2_MOUSE_WB (*(volatile const uint32_t *)(uintptr_t)0x80010018u)

/* The joysticks, a player's three registers 16 bytes after the last's.
 * JOY_BUTTONS is hps_io's joystick_n: right, left, down and up in bits 0
 * to 3, then CONF_STR's J buttons from bit 4: A, B, X, Y, L, R, Select,
 * Start, L2, R2, L3 and R3. JOY_STICKS is {right stick, left stick}, each
 * {Y, X} of -128 to 127, Y down positive. JOY_TRIG is {0, right trigger,
 * left trigger}, 0 to 255. All are 0 for a player Main has nothing for. */
#define JOY_PLAYERS 4
#define JOY_BUTTONS(n) (*(volatile const uint32_t *)(uintptr_t)(0x80010040u + (n) * 16u))
#define JOY_STICKS(n) (*(volatile const uint32_t *)(uintptr_t)(0x80010044u + (n) * 16u))
#define JOY_TRIG(n) (*(volatile const uint32_t *)(uintptr_t)(0x80010048u + (n) * 16u))

/* ROM_SIZE is the size of the ROM in the slot, from the end of the last
 * Load ROM: 0 for none, and past ROM_MAX for one too large, which the
 * slot refused. A file of an odd size reads one more, since hps_io sends
 * it a 16-bit word at a time and the last word's high byte is 0. Each new
 * ROM also ticks MMIO_ROM_UPD, and MMIO_ROM_STOP holds from the start of
 * its download until ROM_SIZE has it. */
#define ROM_SIZE (*(volatile const uint32_t *)(uintptr_t)0x80020000u)

#endif /* _HOST_MISTER_SW_BRIDGE_H_ */
