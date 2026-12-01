/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * rom_deposit for the software machines, where sram[] and xram[] are the
 * memory the 6502 runs out of.
 */

#include "core/rom/rom.h"
#include "core/ria/regs.h"
#include "core/wdc/sram.h"
#include "core/sys/xram.h"

/* A load bypasses the bus, so it has to land the bytes where the bus would
 * have left them. $FF00-$FFF9 is dropped, because the firmware's
 * ria_write_buf drops it too. The $FFFA-$FFFF vectors go to sram[], which
 * shadows every address for the debug views, and to regs[], which is what the
 * RIA answers a read of that window from. */
void rom_deposit(const rom_record_t *rec, const uint8_t *buf)
{
    if (rec->addr > 0xFFFF)
    {
        for (uint32_t i = 0; i < rec->len; i++)
            xram[rec->addr - 0x10000 + i] = buf[i]; /* volatile, so not memcpy */
        return;
    }
    for (uint32_t i = 0; i < rec->len; i++)
    {
        uint32_t a = rec->addr + i;
        if (a < 0xFF00 || a >= 0xFFFA)
            sram[a] = buf[i];
        if (a >= 0xFFFA && a <= 0xFFFF)
            regs[a & 0x1F] = buf[i];
    }
}
