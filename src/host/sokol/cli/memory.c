/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/memory.h"
#include "core/dap/program.h"
#include "core/ria/regs.h"
#include "core/ria/ria.h"
#include "core/sys/xram.h"
#include "core/wdc/sram.h"
#include "core/wdc/via.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* The overlay that a memory names by its path, or by the last names of it, as
 * sound for dialect5.sound: then the one that is loaded now, or else the one
 * in what is loaded now. Without one, OVERLAY_NONE and why. */
static int memory_overlay(const overlays_t *ov, const char *name, size_t len, char *why, size_t why_size)
{
    /* How many there are, are loaded, and are in an overlay that is loaded
     * or in none, and the last of each. */
    int found = overlays_find(ov, name, len), count = 0, loaded = 0, near = 0, there = OVERLAY_NONE, by = OVERLAY_NONE;
    if (found >= 0)
        return found;
    size_t at = (size_t)snprintf(why, why_size, "memory '%.*s' is ambiguous:", (int)len, name);
    for (int i = 0; i < ov->count; i++)
    {
        const overlay_t *o = &ov->at[i];
        const size_t size = strlen(o->name);
        if (size <= len || o->name[size - len - 1] != '.' || memcmp(o->name + size - len, name, len))
            continue;
        count++;
        found = i;
        if (o->loaded)
        {
            loaded++;
            there = i;
        }
        if (o->parent < 0 || ov->at[o->parent].loaded)
        {
            near++;
            by = i;
        }
        if (at < why_size)
            at += (size_t)snprintf(why + at, why_size - at, " %s", o->name);
    }
    if (count == 1)
        return found;
    if (loaded == 1)
        return there;
    if (!loaded && near == 1)
        return by;
    if (!count)
        snprintf(why, why_size, "unknown memory '%.*s'", (int)len, name);
    return OVERLAY_NONE;
}

static bool memory_is_xram(const char *name, size_t len)
{
    return len == 4 && !memcmp(name, "xram", 4);
}

value_status_t memory_lookup(value_pool_t *pool, expr_form_t form, const char *name, size_t len, value_t *out,
                             expr_origin_t *origin, const char *in, size_t in_len)
{
    program_value_t found;
    const overlays_t *ov = program_overlays();
    bool is = false;
    /* Between the parentheses of an overlay a name is that overlay's first,
     * and then one of those around it: LINNUM of dialect4.uint8(LINNUM). */
    if (in_len && ov->count && !memory_is_xram(in, in_len))
    {
        char path[512];
        program_look();
        int o = memory_overlay(ov, in, in_len, pool->why, sizeof pool->why);
        if (o < 0)
            return VALUE_REFUSED;
        for (; o >= 0 && !is; o = ov->at[o].parent)
        {
            const int size = snprintf(path, sizeof path, "%s.%.*s", ov->at[o].name, (int)len, name);
            is = size < (int)sizeof path &&
                 program_look_up((program_form_t)form, path, (size_t)size, &found, pool->why, sizeof pool->why);
        }
    }
    if (!is && !program_look_up((program_form_t)form, name, len, &found, pool->why, sizeof pool->why))
        return VALUE_NAME;
    *out = value_number(found.value);
    if (found.address)
        *origin = (expr_origin_t){name, len, found.xram, found.overlay};
    return VALUE_OK;
}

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

/* Whether numbers can be there, and in which memory. */
static value_status_t memory_resolve(value_pool_t *pool, const expr_place_t *place, int64_t count, bool *in_xram)
{
    const expr_origin_t *of = &place->origin;
    const int len = (int)of->len;
    const overlays_t *ov = program_overlays();
    if (ov->count)
        program_look();
    *in_xram = memory_is_xram(place->space, place->space_len);
    int overlay = OVERLAY_NONE;
    if (place->space_len && !*in_xram)
    {
        overlay = memory_overlay(ov, place->space, place->space_len, pool->why, sizeof pool->why);
        if (overlay < 0)
            return VALUE_REFUSED;
        *in_xram = ov->at[overlay].xram;
    }
    if (of->name && of->xram != *in_xram)
        return value_fail(pool, VALUE_REFUSED, *in_xram ? "'%.*s' is not in XRAM" : "'%.*s' is in XRAM", len, of->name);
    /* A segment that overlays share is in the overlay around them, and in each
     * of them where its addresses are. */
    const bool shares = overlay >= 0 && of->overlay == ov->at[overlay].parent &&
                        place->addr >= ov->at[overlay].start && place->addr < ov->at[overlay].end;
    if (overlay >= 0 && of->name && !shares && !overlays_within(ov, of->overlay, overlay))
        return value_fail(pool, VALUE_REFUSED, "'%.*s' is not in overlay '%s'", len, of->name, ov->at[overlay].name);
    if (overlay >= 0 && !ov->at[overlay].loaded)
        return value_fail(pool, VALUE_REFUSED, "overlay '%s' is not loaded", ov->at[overlay].name);
    if (of->name && of->overlay >= 0 && !ov->at[of->overlay].loaded)
        return value_fail(pool, VALUE_REFUSED, "overlay '%s' is not loaded", ov->at[of->overlay].name);
    if (place->addr < 0 || place->addr > 0xFFFF)
        return value_fail(pool, VALUE_REFUSED, "address must be in range(0, 65536), not %" PRId64, place->addr);
    const int64_t end = place->addr + count * place->size;
    if (end > 0x10000)
        return value_fail(pool, VALUE_REFUSED, "memory out of range: %" PRId64 " bytes at $%04X", count * place->size,
                          (unsigned)place->addr);
    for (int64_t addr = place->addr; addr < end && !*in_xram; addr++)
        if (memory_unassigned((uint32_t)addr))
            return value_fail(pool, VALUE_REFUSED, "address $%04X is unassigned", (unsigned)addr);
    return VALUE_OK;
}

static value_t memory_get(const expr_place_t *place, int64_t i, bool in_xram, bool bus)
{
    uint8_t data[8] = {0};
    for (int k = 0; k < place->size; k++)
    {
        const uint16_t addr = (uint16_t)(place->addr + i * place->size + k);
        if (bus)
            data[k] = memory_bus_read(in_xram, addr);
        else
            memory_peek(in_xram, addr, &data[k]);
    }
    return value_from_memory(data, place->size, place->is_signed);
}

static value_status_t memory_get_all(value_pool_t *pool, const expr_place_t *place, value_t *out, bool bus)
{
    const int64_t count = place->is_list ? place->count : 1;
    bool in_xram;
    const value_status_t status = memory_resolve(pool, place, count, &in_xram);
    if (status != VALUE_OK)
        return status;
    if (!place->is_list)
    {
        *out = memory_get(place, 0, in_xram, bus);
        return VALUE_OK;
    }
    value_t *list = value_alloc(pool, (size_t)count * sizeof *list);
    for (int64_t i = 0; i < count; i++)
        list[i] = memory_get(place, i, in_xram, bus);
    *out = value_list(list, (size_t)count);
    return VALUE_OK;
}

/* Whether a value fits the numbers of a place. */
static value_status_t memory_fits(value_pool_t *pool, const expr_place_t *place, const value_t *v)
{
    if (v->kind != VALUE_NUMBER && v->kind != VALUE_BOOL)
    {
        int64_t unused;
        return value_as_number(pool, "", v, &unused);
    }
    const int bits = 8 * place->size;
    const uint64_t most = UINT64_MAX >> (64 - bits + place->is_signed);
    if (v->negative ? place->is_signed && ~v->bits <= most : v->bits <= most)
        return VALUE_OK;
    char low[24] = "0", high[24] = "18446744073709551616";
    if (most < UINT64_MAX)
        snprintf(high, sizeof high, "%" PRIu64, most + 1);
    if (place->is_signed)
        snprintf(low, sizeof low, "-%s", high);
    return value_fail(pool, VALUE_RANGE, "%sint%d must be in range(%s, %s), not %s", place->is_signed ? "" : "u", bits,
                      low, high, value_shown(pool, v));
}

/* Nothing is written unless all of it can be. */
static value_status_t memory_set_all(value_pool_t *pool, const expr_place_t *place, const value_t *value, bool bus)
{
    const bool list = value->kind == VALUE_LIST;
    const value_t *values = list ? value->list : value;
    const int64_t count = list ? (int64_t)value->count : place->is_list ? place->count : 1;
    bool in_xram;
    value_status_t status = memory_resolve(pool, place, count, &in_xram);
    if (status == VALUE_OK && place->is_list && !list)
        status = value_fail(pool, VALUE_TYPE, "expected a list of %" PRId64 ", not '%s'", place->count, value_type(value));
    if (status == VALUE_OK && place->is_list && count != place->count)
        status = value_fail(pool, VALUE_RANGE, "expected a list of %" PRId64 ", got %" PRId64, place->count, count);
    for (int64_t i = 0; i < count && status == VALUE_OK; i++)
        status = memory_fits(pool, place, &values[i]);
    if (status != VALUE_OK)
        return status;
    for (int64_t i = 0; i < count; i++)
        for (int k = 0; k < place->size; k++)
        {
            const uint16_t addr = (uint16_t)(place->addr + i * place->size + k);
            const uint8_t byte = (uint8_t)(values[i].bits >> (8 * k));
            if (bus)
                memory_bus_write(in_xram, addr, byte);
            else
                memory_poke(in_xram, addr, byte);
        }
    overlays_unseen(program_overlays());
    return VALUE_OK;
}

value_status_t memory_read(value_pool_t *pool, const expr_place_t *place, value_t *out)
{
    return memory_get_all(pool, place, out, false);
}

value_status_t memory_load(value_pool_t *pool, const expr_place_t *place, value_t *out)
{
    return memory_get_all(pool, place, out, true);
}

value_status_t memory_write(value_pool_t *pool, const expr_place_t *place, const value_t *value)
{
    return memory_set_all(pool, place, value, false);
}

value_status_t memory_store(value_pool_t *pool, const expr_place_t *place, const value_t *value)
{
    return memory_set_all(pool, place, value, true);
}

value_status_t memory_code(value_pool_t *pool, const value_t *v, const expr_origin_t *of, uint16_t *addr, int *overlay)
{
    int64_t number;
    const value_status_t status = value_as_number(pool, "address", v, &number);
    if (status != VALUE_OK)
        return status;
    if (number < 0 || number > 0xFFFF)
        return value_fail(pool, VALUE_REFUSED, "address must be in range(0, 65536), not %" PRId64, number);
    if (of->name && of->xram)
        return value_fail(pool, VALUE_REFUSED, "'%.*s' is in XRAM", (int)of->len, of->name);
    *addr = (uint16_t)number;
    *overlay = of->name ? of->overlay : OVERLAY_NONE;
    return VALUE_OK;
}
