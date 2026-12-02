/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _CORE_VGA_PROG_TABLE_H_
#define _CORE_VGA_PROG_TABLE_H_

/* prog.sv's scanline table, as the FPGA firmware writes it and the tests
 * that drive prog.sv write it: for each line and plane, words 0 and 1 are
 * the fill slot and words 2 and 3 the sprite slot. Word 1 is the fill's
 * config pointer. */

#include <stdint.h>

/* Words 0 and 2: the mode and the options word of the XREG call that
 * booked the slot, under an enable bit. */
static inline uint32_t vga_table_word(uint8_t mode, uint16_t options)
{
    return 0x80000000u | ((uint32_t)(mode & 7) << 16) | options;
}

/* Word 3: the sprite count over the config pointer. */
static inline uint32_t vga_table_sprites(uint16_t config_ptr, uint16_t length)
{
    return ((uint32_t)length << 16) | config_ptr;
}

#endif /* _CORE_VGA_PROG_TABLE_H_ */
