/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MACHINE_H_
#define _HOST_MACHINE_H_

#define HOST_IN_FLASH
#define HOST_IN_FLASH_FUNC
#define HOST_IN_RAM
#define HOST_IN_RAM_FUNC
#define HOST_ISR_FUNC
#define HOST_REGISTER_RAM(name) name

#define HID_MAX_SLOTS 16
/* The host's own drive, FS: or the Windows letters, beside SAVE:. The web
 * and libretro builds are this machine with no drive of the host's, and set
 * it to 0 before they include this file (drivers.h). */
#ifndef RP6502_HOST_DRIVE
#define RP6502_HOST_DRIVE 1
#endif
/* A program that ends returns the machine to its monitor. */
#define RP6502_HAS_MONITOR 0
/* This machine makes savestates: its stdio rows keep their STD_SST parts,
 * and SAVE:'s files and folders keep the paths they are reopened by. */
#define RP6502_SST
/* This machine has a debugger, which is told of what an OS call writes into
 * XRAM. */
#define RP6502_DBG
#define TERM_MAX_HEIGHT 30
#define MANIFOLD_RING_SIZE 256
/* The size of the typed queue. */
#define TYPED_QUEUE_SIZE 256
/* The C library's stdout is the host's, so com_printf formats into a buffer
 * of its own. */
#define COM_LIBC_STDOUT 0

#endif /* _HOST_MACHINE_H_ */
