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
 * soft CPU's address is the SDRAM's; and the ROM slot, from 0x00200000 to
 * the end of the 32 MB. Nothing is staged in the ROM slot yet.
 *
 * The window is decoded by bits 17:16 of the address, as the Pocket's is:
 * 0 is the console's UART, 1 the OSD and the clock, 3 the register layout
 * version (VER_REG in mmio.h), and 2 reads 0. */

#ifndef _HOST_MISTER_SW_BRIDGE_H_
#define _HOST_MISTER_SW_BRIDGE_H_

#include <stdint.h>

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

#endif /* _HOST_MISTER_SW_BRIDGE_H_ */
