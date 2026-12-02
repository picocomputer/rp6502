/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_FPGA_SW_FPGA_MACHINE_H_
#define _HOST_FPGA_SW_FPGA_MACHINE_H_

/* What every FPGA host's machine.h shares: the soft CPU has one memory, so
 * the Pico's placement attributes are empty. A host's own machine.h gives
 * HID_MAX_SLOTS and includes this. */

#define HOST_IN_FLASH
#define HOST_IN_FLASH_FUNC
#define HOST_IN_RAM
#define HOST_IN_RAM_FUNC
#define HOST_ISR_FUNC
#define HOST_REGISTER_RAM(name) name

/* A program that ends returns the machine to its monitor. */
#define RP6502_HAS_MONITOR 0
/* The machine plays the one program its menu loaded, so EXEC fails. */
#define RP6502_HAS_EXEC 0
/* Nothing sets the locale, so the firmware prints English and carries no
 * other locale's strings (core/str/str.c). */
#define RP6502_HAS_LOCALE_SETTING 0
#define TERM_MAX_HEIGHT 30
/* The host has no clipboard of its own, so it keeps the clipboard's code
 * page bytes for the machine, which builds core/hid/clip_codepage.c. */
#define CLIP_CODEPAGE 1
/* core/com/manifold.c queues at most 32 bytes of terminal replies in the
 * UART ring, so a ring of 32 takes a full one. A host with a serial line
 * receives into the same ring, at the Pico's size. */
#define MANIFOLD_RING_SIZE 32
/* The size of the typed queue: a mouse report (core/hid/vtmouse.h) goes
 * in whole beside the keys typed. */
#define TYPED_QUEUE_SIZE 32
/* The C library's stdout is the console, so com_printf formats straight to
 * it. */
#define COM_LIBC_STDOUT 1
/* Every FPGA host makes savestates, so its stdio rows keep their STD_SST
 * parts. */
#define RP6502_SST

#endif /* _HOST_FPGA_SW_FPGA_MACHINE_H_ */
