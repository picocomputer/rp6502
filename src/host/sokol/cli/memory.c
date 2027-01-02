/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/memory.h"
#include "host/sokol/cli/class.h"
#include "core/dap/program.h"
#include "core/ria/regs.h"
#include "core/ria/ria.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"
#include "core/wdc/via.h"
#include <inttypes.h>

/* Nothing answers a read of $FF00-$FFCF or takes a write there. */
static bool memory_unassigned(uint32_t addr)
{
    return addr > SRAM_MMAP_HI && addr < VIA_MMAP_LO;
}

bool memory_peek(bool in_xram, uint16_t addr, uint8_t *out)
{
    if (in_xram)
        *out = xram[addr];
    else if (addr >= RIA_MMAP_LO)
        *out = REGS(addr);
    else if (addr >= VIA_MMAP_LO)
        *out = via_reg_peek(addr);
    else
        *out = sram[addr];
    return in_xram || !memory_unassigned(addr);
}

static void memory_poke(bool in_xram, uint16_t addr, uint8_t value)
{
    if (in_xram)
        xram[addr] = value;
    else if (addr >= RIA_MMAP_LO)
        REGS(addr) = value;
    else if (addr >= VIA_MMAP_LO)
        via_reg_poke(addr, value);
    else
        sram[addr] = value;
}

static uint8_t memory_bus_read(bool in_xram, uint16_t addr)
{
    uint8_t value = 0;
    if (!in_xram && addr >= RIA_MMAP_LO)
        value = ria_bus_read(addr);
    else if (!in_xram && addr >= VIA_MMAP_LO)
        value = via_reg_read(addr);
    else
        memory_peek(in_xram, addr, &value);
    return value;
}

/* sram[] takes every byte, the way sram_tick does. */
static void memory_bus_write(bool in_xram, uint16_t addr, uint8_t value)
{
    if (in_xram)
    {
        ria_xram_write(addr, value);
        return;
    }
    sram[addr] = value;
    if (addr >= RIA_MMAP_LO)
        ria_bus_write(addr, value);
    else if (addr >= VIA_MMAP_LO)
        via_reg_write(addr, value);
}

static value_status_t memory_loaded(value_pool_t *pool, int overlay)
{
    const overlays_t *ov = program_overlays();
    if (overlay < 0)
        return VALUE_OK;
    program_look();
    return ov->at[overlay].loaded ? VALUE_OK
                                  : value_fail(pool, VALUE_REFUSED, "overlay '%s' is not loaded", ov->at[overlay].name);
}

/* A variable that the compiler took apart has each part in its place. */
static bool memory_at(const class_bytes_t *at, uint32_t offset, uint32_t size, uint16_t *addr)
{
    const value_place_t *where = at->symbol->where;
    *addr = (uint16_t)(at->symbol->bits + offset);
    return where->there || dwarf_place_at(&where->place, where->offset + offset, size, addr);
}

static bool memory_there(const class_bytes_t *at, uint32_t offset, uint32_t size)
{
    uint16_t addr;
    return memory_at(at, offset, size, &addr);
}

static void memory_get(const class_bytes_t *at, uint32_t offset, uint32_t size, uint8_t *data)
{
    const bool in_xram = at->symbol->where->xram;
    uint16_t addr = 0;
    memory_at(at, offset, size, &addr);
    for (uint32_t i = 0; i < size; i++, addr++)
        if (at->bus)
            data[i] = memory_bus_read(in_xram, addr);
        else
            memory_peek(in_xram, addr, &data[i]);
}

static void memory_put(const class_bytes_t *at, uint32_t offset, uint32_t size, const uint8_t *data)
{
    const bool in_xram = at->symbol->where->xram;
    uint16_t addr = 0;
    memory_at(at, offset, size, &addr);
    for (uint32_t i = 0; i < size; i++, addr++)
        if (at->bus)
            memory_bus_write(in_xram, addr, data[i]);
        else
            memory_poke(in_xram, addr, data[i]);
}

static class_bytes_t memory_bytes(const value_t *symbol, bool bus)
{
    return (class_bytes_t){.there = memory_there, .get = memory_get, .put = memory_put, .symbol = symbol, .bus = bus};
}

/* Whether what is at a symbol can be there. */
static value_status_t memory_check(value_pool_t *pool, const value_t *symbol)
{
    uint32_t size;
    const value_place_t *where = symbol->where;
    const value_status_t status = memory_loaded(pool, where->overlay);
    if (status != VALUE_OK || !where->there)
        return status;
    dwarf_type_measure(symbol->type, &size);
    const uint32_t start = (uint32_t)symbol->bits;
    if (start + (uint64_t)size > 0x10000)
        return value_fail(pool, VALUE_REFUSED, "memory out of range: %" PRIu32 " bytes at $%04X", size, (unsigned)start);
    for (uint32_t addr = start; addr < start + size && !where->xram; addr++)
        if (memory_unassigned(addr))
            return value_fail(pool, VALUE_REFUSED, "address $%04X is unassigned", (unsigned)addr);
    return VALUE_OK;
}

static value_status_t memory_get_all(value_pool_t *pool, const value_t *symbol, value_t *out, bool bus)
{
    const class_bytes_t at = memory_bytes(symbol, bus);
    const value_status_t status = memory_check(pool, symbol);
    return status == VALUE_OK ? class_read(pool, &at, symbol->type, out) : status;
}

static value_status_t memory_set_all(value_pool_t *pool, const value_t *symbol, const value_t *value, bool bus)
{
    const class_bytes_t at = memory_bytes(symbol, bus);
    value_status_t status = memory_check(pool, symbol);
    if (status == VALUE_OK)
        status = class_write(pool, &at, symbol->type, value);
    if (status == VALUE_OK)
        overlays_unseen(program_overlays());
    return status;
}

value_status_t memory_read(value_pool_t *pool, const value_t *symbol, value_t *out)
{
    return memory_get_all(pool, symbol, out, false);
}

value_status_t memory_load(value_pool_t *pool, const value_t *symbol, value_t *out)
{
    return memory_get_all(pool, symbol, out, true);
}

value_status_t memory_write(value_pool_t *pool, const value_t *symbol, const value_t *value)
{
    return memory_set_all(pool, symbol, value, false);
}

value_status_t memory_store(value_pool_t *pool, const value_t *symbol, const value_t *value)
{
    return memory_set_all(pool, symbol, value, true);
}

value_status_t memory_code(value_pool_t *pool, const value_t *v, uint16_t *addr, int *overlay)
{
    value_t at;
    const value_status_t status = value_place(pool, v, &at);
    if (status != VALUE_OK)
        return status;
    const value_place_t *where = at.where;
    if (where->xram && where->name)
        return value_fail(pool, VALUE_REFUSED, "'%.*s' is in XRAM", (int)where->len, where->name);
    if (where->xram)
        return value_fail(pool, VALUE_REFUSED, "address $%04X is in XRAM", (unsigned)at.bits);
    *addr = (uint16_t)at.bits;
    *overlay = where->overlay;
    return VALUE_OK;
}
