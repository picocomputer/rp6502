/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* The staging store as a host's filesystem reads it. The ROM slot is the
 * image the host staged at ROM_IMG, its sw/bridge.h's, read as one file:
 * the host's fs.c hands out the descriptor and passes its calls on here. */

#ifndef _HOST_FPGA_SW_STAGE_H_
#define _HOST_FPGA_SW_STAGE_H_

#include <stdbool.h>
#include <stdint.h>

/* Copies n bytes out of the staging store. A word read there costs what a
 * byte read does, so the copy reads whole words once the source is
 * aligned. The destination is written a byte at a time, since it can
 * start at any address. This is no memcpy, which would also copy the
 * byte-wide windows, where a word read is one byte four times. */
void stage_copy(char *dst, volatile const uint8_t *src, uint32_t n);

/* Opens the ROM slot as a file of len bytes, at its start. It is open
 * until stage_rom_close. */
void stage_rom_open(uint32_t len);
bool stage_rom_used(void);
void stage_rom_close(void);

/* Reads up to count bytes from where the file is, and returns how many. */
uint32_t stage_rom_read(char *buf, uint32_t count);

/* lseek's whence and offset. False, EINVAL, for a position before the
 * start or an unknown whence. */
bool stage_rom_lseek(int8_t whence, int32_t off, int32_t *pos);

#endif /* _HOST_FPGA_SW_STAGE_H_ */
