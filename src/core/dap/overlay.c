/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/dap/overlay.h"

#include <stdlib.h>
#include <string.h>

/* An overlay is loaded when this many of 100 of its bytes are in memory. In
 * BASIC a loaded one has 92 at least, after it modified itself, and any other
 * has 54 at most. */
#define OVERLAY_LIKE 75

static uint32_t u32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int find(const overlays_t *ov, const char *name)
{
    for (int i = 0; i < ov->count; i++)
        if (!strcmp(ov->at[i].name, name))
            return i;
    return OVERLAY_NONE;
}

void overlays_load(overlays_t *ov, const elf_image *im)
{
    memset(ov, 0, sizeof *ov);
    ov->nsections = elf_section_count(im);
    ov->of_section = malloc((size_t)ov->nsections * sizeof *ov->of_section);
    ov->xram = calloc((size_t)ov->nsections, sizeof *ov->xram);
    ov->regions = calloc((size_t)ov->nsections, sizeof *ov->regions);
    if (!ov->of_section || !ov->xram || !ov->regions)
    {
        ov->nsections = 0;
        return;
    }
    for (int i = 0; i < ov->nsections; i++)
        ov->of_section[i] = OVERLAY_NONE;

    int table = -1;
    for (int i = 0; i < ov->nsections; i++)
        if (!strcmp(elf_section_name(im, i), ".mos.memory"))
            table = i;
    if (table < 0)
        return;
    const uint8_t *rows = im->buf + elf_shdr_u32(im, table, 16);
    const char *names = (const char *)im->buf + elf_shdr_u32(im, (int)elf_shdr_u32(im, table, 24), 16);
    for (uint32_t at = 0; at + 24 <= elf_shdr_u32(im, table, 20); at += 24)
    {
        const uint8_t *row = rows + at;
        int section = (int)u32(row);
        ov->xram[section] = u32(row + 4) == 1;
        if (u32(row + 12))
            ov->regions[section] = strdup(names + u32(row + 12));
        if (!u32(row + 8))
            continue;
        const char *name = names + u32(row + 8);
        int id = find(ov, name);
        if (id < 0)
        {
            overlay_t *grown = realloc(ov->at, (size_t)(ov->count + 1) * sizeof *grown);
            if (!grown)
                return;
            ov->at = grown;
            id = ov->count++;
            ov->at[id] = (overlay_t){
                .name = strdup(name),
                .region = strdup(names + u32(row + 12)),
                .xram = ov->xram[section],
                .unit = u32(row + 16),
                .cie = u32(row + 20),
            };
        }
        ov->of_section[section] = (int16_t)id;
        overlay_t *o = &ov->at[id];
        uint32_t size = elf_shdr_u32(im, section, 20);
        if (elf_shdr_u32(im, section, 4) == 8 /* SHT_NOBITS */ || !size)
            continue;
        overlay_part_t *parts = realloc(o->parts, (size_t)(o->nparts + 1) * sizeof *parts);
        uint8_t *bytes = malloc(size);
        if (parts)
            o->parts = parts;
        if (!parts || !bytes)
        {
            free(bytes);
            return;
        }
        memcpy(bytes, im->buf + elf_shdr_u32(im, section, 16), size);
        o->parts[o->nparts++] = (overlay_part_t){bytes, (uint16_t)elf_shdr_u32(im, section, 12), size};
    }

    if (!ov->count || !(ov->seen = calloc(1, sizeof *ov->seen)))
        return;
    ov->seen->behind = true;
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        while (strcmp(ov->at[o->first].region, o->region))
            o->first++;
        for (int k = 0; k < o->nparts; k++)
        {
            o->size += o->parts[k].size;
            if (!o->xram)
                memset(ov->seen->shared + o->parts[k].addr, true, o->parts[k].size);
        }
    }
}

void overlays_free(overlays_t *ov)
{
    for (int i = 0; i < ov->count; i++)
    {
        for (int k = 0; k < ov->at[i].nparts; k++)
            free(ov->at[i].parts[k].bytes);
        free(ov->at[i].parts);
        free(ov->at[i].name);
        free(ov->at[i].region);
    }
    free(ov->at);
    free(ov->of_section);
    free(ov->xram);
    for (int i = 0; i < ov->nsections && ov->regions; i++)
        free(ov->regions[i]);
    free(ov->regions);
    free(ov->seen);
    memset(ov, 0, sizeof *ov);
}

int overlays_of_unit(const overlays_t *ov, uint32_t offset)
{
    for (int i = 0; i < ov->count; i++)
        if (ov->at[i].unit == offset)
            return i;
    return OVERLAY_NONE;
}

int overlays_of_cie(const overlays_t *ov, uint32_t offset)
{
    for (int i = 0; i < ov->count; i++)
        if (ov->at[i].cie == offset)
            return i;
    return OVERLAY_NONE;
}

int overlays_of_section(const overlays_t *ov, int section)
{
    return section < ov->nsections ? ov->of_section[section] : OVERLAY_NONE;
}

const char *overlays_region_of_section(const overlays_t *ov, int section)
{
    return section < ov->nsections ? ov->regions[section] : NULL;
}

/* How many of 100 bytes are the same in memory. */
static unsigned like(const overlay_t *o)
{
    return o->size ? (unsigned)(o->same * 100ull / o->size) : 0;
}

/* The overlay of each region that is most like memory is the one loaded. */
static void choose(const overlays_t *ov)
{
    ov->seen->changed = false;
    for (int i = 0; i < ov->count; i++)
    {
        if (ov->at[i].first != i)
            continue;
        int best = OVERLAY_NONE;
        unsigned most = OVERLAY_LIKE - 1;
        for (int j = i; j < ov->count; j++)
        {
            if (ov->at[j].first != i)
                continue;
            unsigned same = like(&ov->at[j]);
            if (same > most)
                most = same, best = j;
        }
        for (int j = i; j < ov->count; j++)
            if (ov->at[j].first == i)
                ov->at[j].loaded = j == best;
    }
}

void overlays_look(overlays_t *ov, const uint8_t *ram, const uint8_t *xram)
{
    if (!ov->seen)
        return;
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        const uint8_t *memory = o->xram ? xram : ram;
        o->same = 0;
        for (int k = 0; k < o->nparts; k++)
        {
            const overlay_part_t *part = &o->parts[k];
            for (uint32_t n = 0; n < part->size; n++)
                o->same += part->bytes[n] == memory[part->addr + n];
            if (!o->xram)
                memcpy(ov->seen->ram + part->addr, ram + part->addr, part->size);
        }
    }
    ov->seen->behind = false;
    choose(ov);
}

bool overlay_covers(const overlay_t *o, uint16_t addr)
{
    for (int k = 0; k < o->nparts && !o->xram; k++)
        if (addr >= o->parts[k].addr && addr - o->parts[k].addr < (int)o->parts[k].size)
            return true;
    return false;
}

int overlays_at(const overlays_t *ov, uint16_t addr)
{
    for (int i = 0; i < ov->count; i++)
        if (ov->at[i].loaded && overlay_covers(&ov->at[i], addr))
            return i;
    return OVERLAY_NONE;
}

void overlays_look_at(overlays_t *ov, uint16_t pc, const uint8_t *ram, const uint8_t *xram)
{
    if (!overlays_shared(ov, pc))
        return;
    if (ov->seen->behind || ov->seen->ram[pc] != ram[pc])
        overlays_look(ov, ram, xram);
    else if (ov->seen->changed)
        choose(ov);
}

void overlays_wrote(const overlays_t *ov, uint16_t addr, uint8_t data)
{
    if (!overlays_shared(ov, addr) || ov->seen->ram[addr] == data)
        return;
    const uint8_t was = ov->seen->ram[addr];
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        for (int k = 0; k < o->nparts && !o->xram; k++)
        {
            const overlay_part_t *part = &o->parts[k];
            if (addr < part->addr || addr - part->addr >= (int)part->size)
                continue;
            const uint8_t byte = part->bytes[addr - part->addr];
            o->same += (uint32_t)(byte == data) - (uint32_t)(byte == was);
        }
    }
    ov->seen->ram[addr] = data;
    ov->seen->changed = true;
}
