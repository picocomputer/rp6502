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
 * at its bridge address. mister_core has the same two numbers. In the 2 MB,
 * past the soft CPU's memory, mmio.h's MEM_MAX, is the savestate blob,
 * SST_BLOB_MAX bytes at SST_BLOB_BRIDGE, where sw/ss.c makes a save and
 * checks a load, as the Pocket's sw/sleep.c does in its own window.
 *
 * The window is decoded by bits 18:16 of the address: 0 is the console's
 * UART, 1 what hps_io has from Main (the OSD, the clock, the keyboard, the
 * mouse and the joysticks), 2 the ROM slot, 3 the register layout version
 * (VER_REG in mmio.h), 4 hps_io's SD slot 0, the running ROM's .sav, 5
 * the savestates: the OSD's requests, their slots in the DDR3 and the
 * OSD's popups, and 6 the debug console's block in the DDR3. */

#ifndef _HOST_MISTER_SW_BRIDGE_H_
#define _HOST_MISTER_SW_BRIDGE_H_

#include "host/fpga/sw/mmio.h"
#include "mister_version.h"

#include <stdint.h>

#define ROM_BRIDGE 0x00200000u
#define ROM_IMG (STAGE + ROM_BRIDGE)
#define ROM_MAX 0x01E00000u
/* The blob holds what a slot holds past its 8-byte header. */
#define SST_BLOB_BRIDGE MEM_MAX
#define SST_BLOB ((uint8_t *)(uintptr_t)(STAGE + SST_BLOB_BRIDGE))
#define SST_BLOB_MAX (MISTER_SS_SLOT - 8u)
_Static_assert(SST_BLOB_BRIDGE + SST_BLOB_MAX <= ROM_BRIDGE,
               "the savestate blob ends before the ROM slot");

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
/* The OSD's Settings in OSD_STATUS, CONF_STR's O entries on its P1 page,
 * each 0 by default: OSD_KB is the Keyboard, a place in the list
 * RP6502.sv gives it, US first; OSD_REGION and OSD_CITY are the time
 * zone, a region of core/def/tz.def, Etc/UTC first, and a place among
 * its zones, as gen/version.py lists them for the OSD. */
#define OSD_KB(s) ((s) >> 5 & 0x7u)
#define OSD_REGION(s) ((s) >> MISTER_TZ_REGION_SHIFT & MISTER_TZ_REGION_MASK)
#define OSD_CITY(s) ((s) >> MISTER_TZ_CITY_SHIFT & MISTER_TZ_CITY_MASK)

/* OSD_MASK is bits 15:1 of hps_io's status_menumask, which Main reads
 * again while the OSD is open, and whose bit n shows CONF_STR's entries
 * with an h<n> prefix and hides those with H<n>. A write sets them from
 * bits 15:1 of the word; bit 0 is the core's own, a Load ROM has come. */
#define OSD_MASK (*(volatile uint32_t *)(uintptr_t)0x80010024u)

/* The first RTC that Main sends after the core loads, held: the local
 * time in BCD, MSM6242B's layout as hps_io's RTC output has it.
 * RTC_TIME is {day of the month, hour, minute, second} and RTC_DATE is
 * {0x40, day of the week, year in the century, month}, each a byte from
 * bit 31 down. RTC_VALID reads 1 once it has arrived, and Main sends it
 * before it lets the core out of reset. */
#define RTC_TIME (*(volatile const uint32_t *)(uintptr_t)0x80010004u)
#define RTC_DATE (*(volatile const uint32_t *)(uintptr_t)0x80010008u)
#define RTC_VALID (*(volatile const uint32_t *)(uintptr_t)0x8001000Cu)

/* The first TIMESTAMP that Main sends after the core loads, held as the
 * RTC is: seconds since 1970, which Main sends with the RTC. A stock Main
 * sends the MiSTer's local standard time there, and fpga_host.h tells it
 * from UTC by how far it is from the RTC. TIMESTAMP_VALID reads 1 once it
 * has arrived. */
#define TIMESTAMP (*(volatile const uint32_t *)(uintptr_t)0x8001001Cu)
#define TIMESTAMP_VALID (*(volatile const uint32_t *)(uintptr_t)0x80010020u)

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

/* hps_io's SD slot 0, where Main mounts the ROM's save,
 * saves/RP6502/<file>.sav, inside each Load ROM, before its download ends
 * (README.md's The save). SAVE:'s backing, sw/sav.c, is its only user.
 *
 * SD_IMG is the mount: SD_IMG_MOUNTED once Main has mounted the slot,
 * SD_IMG_READONLY for a .sav Main could open only to read, and
 * SD_IMG_COUNT the mounts so far, which wraps. SD_SIZE is the .sav's
 * size as the core knows it: img_size, its bytes, at each mount, 0 for no
 * file, and what the firmware writes there since, as it grows the file,
 * which Main never reports. It holds across the OSD's reset, which runs
 * the ROM again on the same mount. SD_SIZE_HI is img_size's high word, 0
 * once SD_SIZE is written.
 *
 * A request: SD_LBA is its first 512-byte block, and a write of SD_CTL
 * starts it, SD_CTL_READ or SD_CTL_WRITE with SD_CTL_BLOCKS(n), n of
 * 1 to 32 blocks. One written while SD_CTL_BUSY is ignored. SD_CTL reads
 * SD_CTL_BUSY until Main has served it, and SD_CTL_DROPPED when it was
 * taken back before Main took it, by a new mount or by the soft CPU's
 * reset. A read lands the blocks in SD_BUF from its start, and a write
 * sends them from there. SD_BUF is the soft CPU's only while no request
 * is busy, a 32-bit word at a time, little-endian: byte 0 of the request
 * is the low byte of its first word.
 *
 * What Main does with a request is its own, as README.md's The save has
 * it: it reports nothing back. */
#define SD_IMG (*(volatile const uint32_t *)(uintptr_t)0x80040000u)
#define SD_IMG_MOUNTED 0x1u
#define SD_IMG_READONLY 0x2u
#define SD_IMG_COUNT(img) ((img) >> 8 & 0xFFu)
#define SD_SIZE (*(volatile uint32_t *)(uintptr_t)0x80040004u)
#define SD_SIZE_HI (*(volatile const uint32_t *)(uintptr_t)0x80040008u)
#define SD_LBA (*(volatile uint32_t *)(uintptr_t)0x8004000Cu)
#define SD_CTL (*(volatile uint32_t *)(uintptr_t)0x80040010u)
#define SD_CTL_READ 0x1u
#define SD_CTL_WRITE 0x2u
#define SD_CTL_BLOCKS(n) (((uint32_t)(n) - 1u) << 8)
#define SD_CTL_BUSY 0x1u
#define SD_CTL_DROPPED 0x2u
#define SD_BUF ((volatile uint32_t *)(uintptr_t)0x80044000u)
#define SD_BLOCK 512u
#define SD_BUF_SIZE 0x4000u

/* The savestates (README.md's Savestates), sw/ss.c's alone.
 *
 * SS_REQ is what the OSD asked for: SS_REQ_SAVE from a pick of Save state
 * and SS_REQ_LOAD from one of Load state, each held until the firmware
 * writes it back to SS_REQ, and SS_REQ_SAVE_SLOT and SS_REQ_LOAD_SLOT the
 * Savestate Slot, 0 to 3, at that pick. A Load ROM clears both, since
 * Main fills the slots afresh at its start.
 *
 * The slots are SS_SLOT_WORDS 64-bit words each, back to back in the
 * DDR3, which Main mirrors to the ROM's savestate files. SS_ADDR is a
 * word's index from the first slot's start, and steps on after each word.
 * A write of SS_HI writes {SS_HI, SS_LO} there, and one of SS_CTL,
 * SS_CTL_READ, reads the word there into SS_LO and SS_HI, which read it
 * back. SS_CTL reads SS_CTL_BUSY until the DDR3 has the write or has
 * answered the read, and a write of SS_HI or SS_CTL meanwhile is ignored.
 * A word is little-endian, its first byte the low byte of SS_LO.
 *
 * A write of SS_INFO has the OSD show CONF_STR's popup of that number. */
#define SS_REQ (*(volatile uint32_t *)(uintptr_t)0x80050000u)
#define SS_REQ_SAVE 0x1u
#define SS_REQ_LOAD 0x2u
#define SS_REQ_SAVE_SLOT(req) ((req) >> 4 & 3u)
#define SS_REQ_LOAD_SLOT(req) ((req) >> 6 & 3u)
#define SS_ADDR (*(volatile uint32_t *)(uintptr_t)0x80050004u)
#define SS_LO (*(volatile uint32_t *)(uintptr_t)0x80050008u)
#define SS_HI (*(volatile uint32_t *)(uintptr_t)0x8005000Cu)
#define SS_CTL (*(volatile uint32_t *)(uintptr_t)0x80050010u)
#define SS_CTL_READ 0x1u
#define SS_CTL_BUSY 0x1u
#define SS_INFO (*(volatile uint32_t *)(uintptr_t)0x80050014u)
#define SS_INFO_SAVE_REFUSED 1u
#define SS_INFO_SLOT_EMPTY 2u
#define SS_INFO_LOAD_REFUSED 3u
#define SS_SLOTS 4u
#define SS_SLOT_WORDS (MISTER_SS_SLOT / 8u)

/* Window 6, the debug console's block (sw/ddrcon.h): DCON_MAX bytes of the
 * DDR3 from gen/version.py's DCON_BASE, at their offset from DCON_BLOCK,
 * which the soft CPU reads and writes as memory, a byte, a half or a word
 * at a time, never cached, while MiSTer's Linux reads and writes the same
 * bytes through /dev/mem. A read waits for the DDR3, a few hundred
 * nanoseconds, and a write waits for the last access to it to be taken.
 * The DDR3 keeps the block through the OSD's reset and a reload of the
 * core. */
#define DCON_BLOCK ((void *)(uintptr_t)0x80060000u)
#define DCON_MAX MISTER_DCON_MAX

#endif /* _HOST_MISTER_SW_BRIDGE_H_ */
