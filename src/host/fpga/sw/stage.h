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

#include "core/api/api.h"
#include "core/api/std.h"

#include <stdbool.h>
#include <stdint.h>

/* Copies n bytes out of the staging store. A word read there costs what a
 * byte read does, so the copy reads whole words once the source is
 * aligned. The destination is written a byte at a time, since it can
 * start at any address. This is no memcpy, which would also copy the
 * byte-wide windows, where a word read is one byte four times. */
void stage_copy(char *dst, volatile const uint8_t *src, uint32_t n);

/* The ROM slot's descriptor, the same on every FPGA host. It is one past
 * the eight files a filesystem hands out, the number osal/fat/fat.h gives
 * FAT_DESC_ROM, so it stays clear of them when osal/fat comes to these
 * hosts. */
#define STAGE_DESC_ROM 8

/* Opens the ROM slot as a file of len bytes, the host's length of what it
 * staged, at its start: STAGE_DESC_ROM, or -1 with ENOMEM when len is past
 * the host's ROM_MAX. A len of 0 is an empty file, which the loader
 * refuses as on every machine; a host with nothing staged does not call
 * this. It is open until it is closed. */
int stage_rom_adopt(uint32_t len, api_errno *err);

/* Whether desc is the ROM slot, open. A host's fs.c passes such a
 * descriptor's calls on to these. */
bool stage_rom_desc(int desc);
std_rw_result stage_rom_close(void);
std_rw_result stage_rom_read(char *buf, uint32_t count, uint32_t *got);

/* lseek's whence and offset: EINVAL for a position before the start or an
 * unknown whence. */
int stage_rom_lseek(int8_t whence, int32_t off, int32_t *pos, api_errno *err);

#endif /* _HOST_FPGA_SW_STAGE_H_ */
