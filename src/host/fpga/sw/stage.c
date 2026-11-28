/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "stage.h"
#include "sw/bridge.h"

#include "core/sys/sst.h"

#include <assert.h>
#include <stdio.h>

void stage_copy(char *dst, volatile const uint8_t *src, uint32_t n)
{
    for (; n && ((uintptr_t)src & 3u); n--)
        *dst++ = (char)*src++;
    for (; n >= 4; n -= 4, src += 4)
    {
        uint32_t w = *(volatile const uint32_t *)src;
        *dst++ = (char)w;
        *dst++ = (char)(w >> 8);
        *dst++ = (char)(w >> 16);
        *dst++ = (char)(w >> 24);
    }
    while (n--)
        *dst++ = (char)*src++;
}

static struct
{
    bool used;
    uint32_t len;
    uint32_t pos;
} stage_rom;

#define STAGE_SST(X) \
    X(SKIP, stage_rom, "opened again by the ASSET row's reopen")
SST_TABLE(stage, STAGE_SST)

void stage_rom_open(uint32_t len)
{
    assert(!stage_rom.used);
    stage_rom.used = true;
    stage_rom.len = len;
    stage_rom.pos = 0;
}

bool stage_rom_used(void)
{
    return stage_rom.used;
}

void stage_rom_close(void)
{
    stage_rom.used = false;
    stage_rom.pos = 0;
}

uint32_t stage_rom_read(char *buf, uint32_t count)
{
    uint32_t n = stage_rom.pos < stage_rom.len ? stage_rom.len - stage_rom.pos : 0;
    if (n > count)
        n = count;
    stage_copy(buf, ROM_IMG + stage_rom.pos, n);
    stage_rom.pos += n;
    return n;
}

bool stage_rom_lseek(int8_t whence, int32_t off, int32_t *pos)
{
    int32_t from = whence == SEEK_SET   ? 0
                   : whence == SEEK_CUR ? (int32_t)stage_rom.pos
                   : whence == SEEK_END ? (int32_t)stage_rom.len
                                        : -1;
    if (from < 0 || off < -from)
        return false;
    stage_rom.pos = (uint32_t)(from + off);
    *pos = (int32_t)stage_rom.pos;
    return true;
}
