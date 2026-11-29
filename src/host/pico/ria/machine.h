/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _HOST_MACHINE_H_
#define _HOST_MACHINE_H_

#include <pico.h>

/* Code and data take separate sections, because GCC rejects both in one
 * named section of a file. A function the compiler inlines lands where its
 * caller is, so HOST_IN_FLASH_FUNC is never inlined. */
#define HOST_IN_FLASH __in_flash("data")
#define HOST_IN_FLASH_FUNC __noinline __in_flash("code")
#define HOST_IN_RAM __not_in_flash("data")
#define HOST_IN_RAM_FUNC __not_in_flash("code")
/* An interrupt handler runs from RAM with everything it calls inlined. */
#define HOST_ISR_FUNC __attribute__((flatten, optimize("O3"))) __not_in_flash("code")
/* The RIA registers, in core 1's stack bank outside the striped SRAM. The
 * section is NOLOAD, so they keep their values through a reboot; see
 * pico/ld/section_extra_post_scratch.incl. */
#define HOST_REGISTER_RAM(name) __attribute__((section(".scratch_x_noload." #name))) name
/* A zeroed static in a .bss section of its own, which the linker, sorting
 * .bss by alignment, can place where a large alignment costs no padding. */
#define HOST_BSS_OWN(name) __attribute__((section(".bss." #name))) name

#define HID_MAX_SLOTS 16
/* A program that ends returns the machine to its monitor. */
#define RP6502_HAS_MONITOR 1
/* The C library's stdout is the console, so com_printf formats straight to
 * it. */
#define COM_LIBC_STDOUT 1
/* The size of the UART's input ring. */
#define MANIFOLD_RING_SIZE 32
/* The size of the typed queue: a mouse report (core/hid/vtmouse.h) goes
 * in whole beside the keys typed. */
#define TYPED_QUEUE_SIZE 32

/* The console's terminal follows the VGA's, which is this tall. */
#define TERM_MAX_HEIGHT 32
/* The host has no clipboard of its own, so it keeps the clipboard's code
 * page bytes for the machine, which builds core/hid/clip_codepage.c. */
#define CLIP_CODEPAGE 1

/* It keeps the console's text, and draws nothing: text cells. */
#define TERM_CELL_TEXT 1

/* ROMs load from the USB drives too, so osal/fat keeps a ROM file. */
#define FAT_ROM_FIL 1
/* SAVE:'s .sav is a file on a USB drive (osal/pico/sav.c). */
#define FAT_SAV_FIL 1


#endif /* _HOST_MACHINE_H_ */
