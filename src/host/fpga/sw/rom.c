/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * rom_deposit for core/rom/rom.c's loader: the 6502's RAM, XRAM and the
 * RIA's vector registers through the machine's windows.
 */

#include "mmio.h"
#include "core/rom/rom.h"

/* $FF00-$FFF9 is the RIA's and dropped, as a 6502 write there would be.
 * The $FFFA-$FFFF vectors go to the RAM and to the registers the RIA
 * answers a read of that window from. */
void rom_deposit(const rom_record_t *rec, const uint8_t *buf)
{
    for (uint32_t i = 0; i < rec->len; i++)
    {
        uint32_t a = rec->addr + i;
        uint8_t b = buf[i];
        if (a > 0xFFFF)
            XRAM_WIN[a - 0x10000] = b;
        else if (a < 0xFF00 || a >= 0xFFFA)
            SRAM[a] = b;
        if (a >= 0xFFFA && a <= 0xFFFF)
            REGS_WIN[a & 0x1F] = b;
    }
}
