/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/dap/overlay.h"

#include <stdlib.h>
#include <string.h>

/* An overlay that is told by its bytes is loaded when this many of 100 of them
 * are in memory. In BASIC a loaded one has 92 at least, after it modified
 * itself, and any other has 54 at most. */
#define OVERLAY_LIKE 75

#define NONE 0xFFFFFFFFu
#define SHT_NOBITS 8 /* the sh_type of a section with room and no bytes */

static uint32_t u32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* A table of a section and the names that its numbers lead to. */
typedef struct
{
    const uint8_t *at;
    uint32_t size;
    const char *names;
    uint32_t names_size;
} table_t;

/* Whether what a section header says of its bytes is inside the file. */
static bool inside(const elf_image *im, int section)
{
    return (uint64_t)elf_shdr_u32(im, section, 16) + elf_shdr_u32(im, section, 20) <= (uint64_t)im->size;
}

/* False when the file has no such table, or not all of it and of its names. */
static bool table(const elf_image *im, const char *name, table_t *t)
{
    for (int i = 0; i < elf_section_count(im); i++)
    {
        if (strcmp(elf_section_name(im, i), name))
            continue;
        const uint32_t names = elf_shdr_u32(im, i, 24);
        if (!inside(im, i) || names >= (uint32_t)elf_section_count(im) || !inside(im, (int)names))
            return false;
        *t = (table_t){im->buf + elf_shdr_u32(im, i, 16), elf_shdr_u32(im, i, 20),
                       (const char *)im->buf + elf_shdr_u32(im, (int)names, 16), elf_shdr_u32(im, (int)names, 20)};
        return true;
    }
    return false;
}

/* A name of a table. One that is not in the file is the empty one. */
static const char *name_at(const table_t *t, uint32_t offset)
{
    return offset < t->names_size ? t->names + offset : "";
}

static const char *last_of(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot ? dot + 1 : path;
}

static overlay_waits_t waits(const elf_image *im, const table_t *t, const uint8_t *r)
{
    const uint32_t bits = u32(r + 24);
    overlay_waits_t w = {.offset = u32(r + 40), .count = u32(r + 44)};
    if (bits & 16)
    {
        w.kind = OVERLAY_WAITS_ASSET;
        w.in = strdup(name_at(t, u32(r + 36)));
    }
    else if ((bits & 32) && u32(r + 36) < (uint32_t)elf_section_count(im))
    {
        w.kind = OVERLAY_WAITS_SECTION;
        w.in = strdup(elf_section_name(im, (int)u32(r + 36)));
        w.xram = bits & 64;
        w.addr = (uint16_t)(elf_shdr_u32(im, (int)u32(r + 36), 12) + w.offset);
    }
    return w;
}

/* The overlays and the regions, from .rp6.overlays. */
static bool load_records(overlays_t *ov, const elf_image *im)
{
    table_t t;
    if (!table(im, ".rp6.overlays", &t))
        return true;
    const uint32_t count = t.size / 52;
    /* A record is in one that comes before it, an overlay, and an overlay or
     * a region is in a region that does. A file where that is not so has none. */
    for (uint32_t i = 0; i < count; i++)
    {
        const uint8_t *r = t.at + i * 52;
        const uint32_t outer = u32(r + 8), region = u32(r + 12);
        if (outer != NONE && (outer >= i || u32(t.at + outer * 52)))
            return true;
        if (region != NONE && (region >= i || !u32(t.at + region * 52)))
            return true;
    }
    int *index = malloc(count * sizeof *index); /* of each record among the overlays, or the regions */
    ov->at = calloc(count, sizeof *ov->at);
    ov->regions = calloc(count, sizeof *ov->regions);
    if (!index || !ov->at || !ov->regions)
    {
        free(index);
        return false;
    }
    for (uint32_t i = 0; i < count; i++)
    {
        const uint8_t *r = t.at + i * 52;
        const uint32_t bits = u32(r + 24);
        char *name = strdup(name_at(&t, u32(r + 4)));
        const int outer = u32(r + 8) == NONE ? OVERLAY_NONE : index[u32(r + 8)];
        const int region = u32(r + 12) == NONE ? -1 : index[u32(r + 12)];
        if (u32(r))
        {
            index[i] = ov->nregions;
            ov->regions[ov->nregions++] = (overlay_region_t){
                .name = name, .last = last_of(name), .overlay = outer, .region = region, .xram = bits & 1,
                .start = u32(r + 16), .end = u32(r + 20), .waits = waits(im, &t, r)};
            continue;
        }
        index[i] = ov->count;
        overlay_t *o = &ov->at[ov->count++];
        *o = (overlay_t){
            .name = name, .last = last_of(name), .parent = outer, .region = region,
            .depth = outer < 0 ? 0 : ov->at[outer].depth + 1,
            .xram = bits & 1, .start = u32(r + 16), .end = u32(r + 20),
            .tested = bits & 4, .equals = bits & 8, .test_xram = bits & 512,
            .test_addr = (uint16_t)u32(r + 28), .test_value = (uint8_t)u32(r + 32),
            .with = bits & 128 ? strdup(name_at(&t, u32(r + 48))) : NULL, .with_region = bits & 256,
            .waits = waits(im, &t, r), .unit = NONE, .cie = NONE};
        if (o->depth > ov->depth)
            ov->depth = o->depth;
        ov->xram = ov->xram || o->xram || o->test_xram;
    }
    free(index);
    return true;
}

/* How much of two overlays is at the same addresses. */
enum
{
    TOUCH_NOT,
    TOUCH_ROOM,  /* only the room of both */
    TOUCH_BYTES, /* bytes of one and bytes or room of the other */
};

/* Notes of two overlays how much of them is at the same addresses, by a section
 * of each that is in it or in one of those in it. They take turns only in the
 * same overlay, or in none, or in one region. */
static void touch(overlays_t *ov, const elf_image *im, int s, int t)
{
    const uint64_t a = elf_shdr_u32(im, s, 12), b = elf_shdr_u32(im, t, 12);
    const uint32_t size_a = elf_shdr_u32(im, s, 20), size_b = elf_shdr_u32(im, t, 20);
    if (ov->in_xram[s] != ov->in_xram[t] || !size_a || !size_b || a >= b + size_b || b >= a + size_a)
        return;
    const bool room = elf_shdr_u32(im, s, 4) == SHT_NOBITS && elf_shdr_u32(im, t, 4) == SHT_NOBITS;
    const uint8_t how = room ? TOUCH_ROOM : TOUCH_BYTES;
    for (int i = ov->of_section[s]; i >= 0; i = ov->at[i].parent)
        for (int k = ov->of_section[t]; k >= 0; k = ov->at[k].parent)
        {
            const overlay_t *one = &ov->at[i], *other = &ov->at[k];
            uint8_t *most = &ov->touches[(size_t)i * (size_t)ov->count + (size_t)k];
            if (i != k && (one->parent == other->parent || (one->region >= 0 && one->region == other->region)) &&
                *most < how)
                *most = how;
        }
}

static bool load_touches(overlays_t *ov, const elf_image *im)
{
    ov->touches = calloc((size_t)ov->count * (size_t)ov->count, 1);
    for (int s = 0; s < ov->nsections && ov->touches; s++)
        for (int t = 0; t < ov->nsections && ov->of_section[s] >= 0; t++)
            if (ov->of_section[t] >= 0)
                touch(ov, im, s, t);
    return ov->touches != NULL;
}

/* What each section is in, from .rp6.memory, and the bytes of each overlay. A
 * row that names no section or no overlay of the file is passed over. */
static bool load_rows(overlays_t *ov, const elf_image *im)
{
    table_t t;
    if (!table(im, ".rp6.memory", &t))
        return true;
    for (uint32_t row_at = 0; row_at + 24 <= t.size; row_at += 24)
    {
        const uint8_t *row = t.at + row_at;
        if (u32(row) >= (uint32_t)ov->nsections)
            continue;
        const int section = (int)u32(row);
        ov->in_xram[section] = u32(row + 4) == 1;
        if (u32(row + 12) && !ov->region_of[section])
            ov->region_of[section] = strdup(name_at(&t, u32(row + 12)));
        if (!u32(row + 8))
            continue;
        const char *name = name_at(&t, u32(row + 8));
        const int id = overlays_find(ov, name, strlen(name));
        if (id < 0)
            continue;
        ov->of_section[section] = (int16_t)id;
        overlay_t *o = &ov->at[id];
        o->unit = u32(row + 16);
        o->cie = u32(row + 20);
        const uint32_t size = elf_shdr_u32(im, section, 20);
        if (elf_shdr_u32(im, section, 4) == SHT_NOBITS || !size)
            continue;
        if (!inside(im, section) || (uint64_t)elf_shdr_u32(im, section, 12) + size > 0x10000)
            continue;
        overlay_part_t *parts = realloc(o->parts, (size_t)(o->nparts + 1) * sizeof *parts);
        uint8_t *bytes = malloc(size);
        if (parts)
            o->parts = parts;
        if (!parts || !bytes)
        {
            free(bytes);
            return false;
        }
        memcpy(bytes, im->buf + elf_shdr_u32(im, section, 16), size);
        const bool data = elf_shdr_u32(im, section, 8) & 0x20000000;
        o->parts[o->nparts++] = (overlay_part_t){bytes, (uint16_t)elf_shdr_u32(im, section, 12), size, !data,
                                                    ov->in_xram[section]};
        o->part_xram = o->part_xram || ov->in_xram[section];
        ov->xram = ov->xram || ov->in_xram[section];
    }
    return true;
}

/* Whether what tells of an overlay tells that one around it is there too: its
 * bytes do, and the loaded= of one with no bytes when the one around it has
 * none of its own either. */
static bool tells_of(const overlay_t *o, const overlay_t *outer)
{
    return !outer->tested && (o->size || (o->tested && !outer->size));
}

void overlays_load(overlays_t *ov, const elf_image *im)
{
    memset(ov, 0, sizeof *ov);
    ov->nsections = elf_section_count(im);
    ov->of_section = malloc((size_t)ov->nsections * sizeof *ov->of_section);
    ov->in_xram = calloc((size_t)ov->nsections, sizeof *ov->in_xram);
    ov->region_of = calloc((size_t)ov->nsections, sizeof *ov->region_of);
    if (!ov->of_section || !ov->in_xram || !ov->region_of)
    {
        ov->nsections = 0;
        return;
    }
    for (int i = 0; i < ov->nsections; i++)
        ov->of_section[i] = OVERLAY_NONE;
    if (!load_records(ov, im) || !load_rows(ov, im))
        return;

    if (!ov->count || !load_touches(ov, im) || !(ov->seen = calloc(1, sizeof *ov->seen)))
        return;
    ov->seen->behind = true;
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        if (o->tested && !o->test_xram)
            ov->seen->marks[o->test_addr] |= OVERLAY_SEEN_TEST;
        for (int k = 0; k < o->nparts; k++)
        {
            o->size += o->parts[k].size;
            o->rom_size += o->parts[k].rom ? o->parts[k].size : 0;
            for (uint32_t n = 0; n < o->parts[k].size && !o->parts[k].xram; n++)
                ov->seen->marks[o->parts[k].addr + n] |= OVERLAY_SEEN_BYTES;
        }
        for (int outer = o->parent; outer >= 0; outer = ov->at[outer].parent)
            o->tells = o->tells || tells_of(o, &ov->at[outer]);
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
        free(ov->at[i].with);
        free(ov->at[i].waits.in);
    }
    for (int i = 0; i < ov->nregions; i++)
    {
        free(ov->regions[i].name);
        free(ov->regions[i].waits.in);
    }
    free(ov->at);
    free(ov->regions);
    free(ov->of_section);
    free(ov->in_xram);
    free(ov->touches);
    for (int i = 0; i < ov->nsections && ov->region_of; i++)
        free(ov->region_of[i]);
    free(ov->region_of);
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
    return section < ov->nsections ? ov->region_of[section] : NULL;
}

bool overlays_section_in_xram(const overlays_t *ov, int section)
{
    return section < ov->nsections && ov->in_xram[section];
}

int overlays_find(const overlays_t *ov, const char *name, size_t len)
{
    for (int i = 0; i < ov->count; i++)
        if (!strncmp(ov->at[i].name, name, len) && !ov->at[i].name[len])
            return i;
    return OVERLAY_NONE;
}

bool overlays_within(const overlays_t *ov, int overlay, int outer)
{
    while (overlay >= 0 && overlay != outer)
        overlay = ov->at[overlay].parent;
    return overlay == outer;
}

/* How many of 100 bytes are the same in memory. */
static unsigned like(const overlay_t *o)
{
    return o->size ? (unsigned)(o->same * 100ull / o->size) : 0;
}

/* Whether the bytes of an overlay say that it is there: most of them all, or
 * most of those that the ROM loads, while the program has not loaded the rest. */
static bool told(const overlay_t *o)
{
    return o->count == OVERLAY_COUNT_EXACT &&
           (like(o) >= OVERLAY_LIKE || (o->rom_size && o->rom_same * 100ull / o->rom_size >= OVERLAY_LIKE));
}

static bool passes(const overlay_t *o, uint8_t byte)
{
    return o->equals ? byte == o->test_value : byte != 0;
}

/* Counts the bytes of an overlay that are in memory. One that its bytes tell
 * of needs OVERLAY_LIKE of 100, of all or of those that the ROM loads, and the
 * count stops when it can have neither. */
static void count_bytes(overlay_t *o, const uint8_t *ram, const uint8_t *xram)
{
    const uint32_t spare = o->tested ? o->size : (uint32_t)(o->size * (100ull - OVERLAY_LIKE) / 100);
    const uint32_t rom_spare = (uint32_t)(o->rom_size * (100ull - OVERLAY_LIKE) / 100);
    uint32_t other = 0, rom_other = 0;
    o->same = o->rom_same = 0;
    o->count = OVERLAY_COUNT_SHORT;
    for (int k = 0; k < o->nparts; k++)
    {
        const overlay_part_t *part = &o->parts[k];
        const uint8_t *memory = part->xram ? xram : ram;
        for (uint32_t n = 0; n < part->size; n++)
            if (part->bytes[n] == memory[part->addr + n])
            {
                o->same++;
                o->rom_same += part->rom;
            }
            else
            {
                other++;
                rom_other += part->rom;
                if (other > spare && (!o->rom_size || rom_other > rom_spare))
                    return;
            }
    }
    o->count = OVERLAY_COUNT_EXACT;
}

static void count(const overlays_t *ov, overlay_t *o, const uint8_t *ram, const uint8_t *xram)
{
    const uint64_t t0 = ov->clock ? ov->clock() : 0;
    count_bytes(o, ram, xram);
    if (ov->clock)
        o->compared_ns += ov->clock() - t0;
}

static bool told_now(const overlays_t *ov, overlay_t *o, const uint8_t *ram, const uint8_t *xram)
{
    if (o->count == OVERLAY_COUNT_STALE)
        count(ov, o, ram, xram);
    return told(o);
}

/* The same for one around it: one with no bytes has only its loaded= to tell. */
static bool tells_now(const overlays_t *ov, overlay_t *o, const uint8_t *ram, const uint8_t *xram)
{
    return o->size ? told_now(ov, o, ram, xram) : passes(o, (o->test_xram ? xram : ram)[o->test_addr]);
}

/* Whether an overlay is there by what tells of it alone: its parent, then its
 * byte, or else its bytes and those in it that tell of it. One that came with
 * a place is there from when its bytes are, once for each time its parent
 * arrives. by is the one that told, itself or one in it. */
static bool there(overlays_t *ov, overlay_t *o, const uint8_t *ram, const uint8_t *xram, const overlay_t **by)
{
    *by = o;
    if (o->parent >= 0 && !ov->at[o->parent].loaded)
    {
        if (!o->tells)
            o->count = OVERLAY_COUNT_STALE;
        return false;
    }
    if (o->tested)
        return passes(o, (o->test_xram ? xram : ram)[o->test_addr]);
    if (o->with)
    {
        const uint32_t arrival = o->parent >= 0 ? ov->at[o->parent].arrived : 0;
        if (o->arrival != arrival)
        {
            o->arrival = arrival;
            o->came = OVERLAY_CAME_WAITING;
        }
        if (o->came == OVERLAY_CAME_GONE)
            return false;
    }
    bool is = told_now(ov, o, ram, xram);
    for (int i = (int)(o - ov->at) + 1; i < ov->count && !is; i++)
    {
        *by = &ov->at[i];
        is = ov->at[i].tells && tells_of(&ov->at[i], o) && overlays_within(ov, i, (int)(o - ov->at)) &&
             tells_now(ov, &ov->at[i], ram, xram);
    }
    if (o->with && is)
        o->came = OVERLAY_CAME_THERE;
    else if (o->with && o->came == OVERLAY_CAME_THERE)
    {
        o->came = OVERLAY_CAME_GONE;
        o->count = OVERLAY_COUNT_STALE;
    }
    return is;
}

/* Notes when what is there of an overlay came, by the one whose bytes told. */
static void note_since(overlay_t *o, const overlay_t *by, uint32_t looks)
{
    const uint32_t size[2] = {by->rom_size, by->size - by->rom_size}, same[2] = {by->rom_same, by->same - by->rom_same};
    for (int data = 0; data < 2; data++)
        if (!o->maybe || !size[data] || same[data] * 100ull / size[data] < OVERLAY_LIKE)
            o->since[data] = 0;
        else if (!o->since[data])
            o->since[data] = looks;
}

static int touches(const overlays_t *ov, const overlay_t *a, const overlay_t *b)
{
    return ov->touches[(size_t)(a - ov->at) * (size_t)ov->count + (size_t)(b - ov->at)];
}

/* Whether no byte of one is at the address of a byte of the other. */
static bool apart(const overlay_t *a, const overlay_t *b)
{
    for (int i = 0; i < a->nparts; i++)
        for (int k = 0; k < b->nparts; k++)
            if (a->parts[i].xram == b->parts[k].xram && a->parts[i].addr < b->parts[k].addr + b->parts[k].size &&
                b->parts[k].addr < a->parts[i].addr + a->parts[i].size)
                return false;
    return true;
}

/* Above 0 when a came later than b, below 0 when b did, by the last of their
 * bytes, and 0 when nothing tells. Of what one look found, the ROM loaded its
 * part before the program loaded any. */
static int later(const overlay_t *a, const overlay_t *b)
{
    const uint32_t last_a = a->since[0] > a->since[1] ? a->since[0] : a->since[1];
    const uint32_t last_b = b->since[0] > b->since[1] ? b->since[0] : b->since[1];
    if (last_a != last_b)
        return last_a > last_b ? 1 : -1;
    return (a->since[1] == last_a) - (b->since[1] == last_b);
}

/* Of two that meet, the one with a byte that says so: where loaded= is given
 * the byte decides. Then the one that came later, if their bytes do not meet,
 * because one leaves the bytes of the other as they are. Then the one more
 * like memory, then the first. */
static bool beats(const overlay_t *a, const overlay_t *b)
{
    if (a->tested != b->tested)
        return a->tested;
    const int order = !a->tested && apart(a, b) ? later(a, b) : 0;
    if (order)
        return order > 0;
    if (like(a) != like(b))
        return like(a) > like(b);
    return a < b;
}

/* Chooses among the overlays that have depth overlays around them. */
static void choose(overlays_t *ov, int depth, const uint8_t *ram, const uint8_t *xram)
{
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        o->settled = false;
        if (o->depth != depth)
            continue;
        const overlay_t *by;
        o->maybe = there(ov, o, ram, xram, &by);
        note_since(o, by, ov->seen->looks);
    }
    /* A byte tells that an overlay is there, and its bytes are counted only
     * while the byte of another one says the same of the same place. */
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        if (o->depth != depth || !o->tested)
            continue;
        bool met = false;
        for (int j = 0; j < ov->count && o->maybe && !met; j++)
            met = j != i && ov->at[j].depth == depth && ov->at[j].tested && ov->at[j].maybe && touches(ov, o, &ov->at[j]) == TOUCH_BYTES;
        if (!met)
            o->count = OVERLAY_COUNT_STALE;
        else if (o->count != OVERLAY_COUNT_EXACT)
            count(ov, o, ram, xram);
    }
    for (;;)
    {
        /* One that none of those it meets beats, or the first when each is beaten. */
        overlay_t *best = NULL;
        for (int i = 0, beaten = 1; i < ov->count && beaten; i++)
        {
            overlay_t *o = &ov->at[i];
            if (o->depth != depth || !o->maybe || o->settled)
                continue;
            beaten = 0;
            for (int j = 0; j < ov->count && !beaten; j++)
            {
                const overlay_t *other = &ov->at[j];
                beaten = other->depth == depth && other->maybe && !other->settled &&
                         touches(ov, o, other) == TOUCH_BYTES && beats(other, o);
            }
            if (!best || !beaten)
                best = o;
        }
        if (!best)
            break;
        best->settled = true;
        for (int i = 0; i < ov->count; i++)
        {
            overlay_t *o = &ov->at[i];
            if (o->depth == depth && o->maybe && !o->settled && touches(ov, best, o) == TOUCH_BYTES)
                o->maybe = false;
        }
    }
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        if (o->depth != depth)
            continue;
        o->arrived += o->maybe && !o->loaded;
        o->loaded = o->maybe;
    }
}

/* Whether a byte that the last look went by is another now, with no report
 * of the write: a ROM that was loaded, or a byte that the debugger set. Only
 * the bytes that were counted and the bytes that tell are compared. */
static bool unseen(const overlays_t *ov, const uint8_t *ram)
{
    const overlays_seen_t *seen = ov->seen;
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        if (o->tested && !o->test_xram && seen->ram[o->test_addr] != ram[o->test_addr])
            return true;
        if (o->count == OVERLAY_COUNT_STALE)
            continue;
        const uint64_t t0 = ov->clock ? ov->clock() : 0;
        bool other = false;
        for (int k = 0; k < o->nparts && !other; k++)
            other = !o->parts[k].xram && memcmp(seen->ram + o->parts[k].addr, ram + o->parts[k].addr, o->parts[k].size) != 0;
        if (ov->clock)
            o->compared_ns += ov->clock() - t0;
        if (other)
            return true;
    }
    return false;
}

/* all: XRAM is looked at too, and RAM for writes that nobody reported. */
static void look(overlays_t *ov, const uint8_t *ram, const uint8_t *xram, bool all)
{
    overlays_seen_t *seen = ov->seen;
    const bool at_xram = all && ov->xram;
    if (all && !seen->behind)
        seen->behind = unseen(ov, ram);
    if (!seen->behind && !seen->changed && !at_xram)
        return;
    for (int i = 0; i < ov->count; i++)
        if (seen->behind || (at_xram && ov->at[i].part_xram))
            ov->at[i].count = OVERLAY_COUNT_STALE;
    if (seen->behind)
        memcpy(seen->ram, ram, sizeof seen->ram);
    seen->behind = seen->changed = false;
    seen->looks++;
    for (int depth = 0; depth <= ov->depth; depth++)
        choose(ov, depth, ram, xram);
}

void overlays_look(overlays_t *ov, const uint8_t *ram, const uint8_t *xram)
{
    if (ov->seen)
        look(ov, ram, xram, true);
}

void overlays_look_timed(overlays_t *ov, const uint8_t *ram, const uint8_t *xram, uint64_t (*clock)(void))
{
    ov->clock = clock;
    overlays_look(ov, ram, xram);
    ov->clock = NULL;
}

void overlays_look_reported(overlays_t *ov, const uint8_t *ram, const uint8_t *xram)
{
    if (ov->seen)
        look(ov, ram, xram, false);
}

bool overlays_take_turns(const overlays_t *ov, int a, int b)
{
    /* The overlay around each, or itself, that is in what the other's is in. */
    while (ov->at[a].depth > ov->at[b].depth)
        a = ov->at[a].parent;
    while (ov->at[b].depth > ov->at[a].depth)
        b = ov->at[b].parent;
    while (ov->at[a].parent != ov->at[b].parent)
    {
        a = ov->at[a].parent;
        b = ov->at[b].parent;
    }
    return a != b && touches(ov, &ov->at[a], &ov->at[b]);
}

int overlays_instead(const overlays_t *ov, int overlay)
{
    for (int i = 0; i < ov->count; i++)
        if (i != overlay && ov->at[i].loaded && touches(ov, &ov->at[i], &ov->at[overlay]))
            return i;
    return OVERLAY_NONE;
}

void overlays_restart(const overlays_t *ov)
{
    for (int i = 0; i < ov->count; i++)
    {
        ov->at[i].came = OVERLAY_CAME_WAITING;
        ov->at[i].since[0] = ov->at[i].since[1] = 0;
    }
    overlays_unseen(ov);
}

bool overlay_covers(const overlay_t *o, uint16_t addr)
{
    for (int k = 0; k < o->nparts; k++)
        if (!o->parts[k].xram && addr >= o->parts[k].addr && addr - o->parts[k].addr < (int)o->parts[k].size)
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

bool overlays_vacant(const overlays_t *ov, uint16_t addr)
{
    return overlays_shared(ov, addr) && overlays_at(ov, addr) == OVERLAY_NONE;
}

void overlays_look_at(overlays_t *ov, uint16_t pc, const uint8_t *ram, const uint8_t *xram)
{
    if (!overlays_shared(ov, pc))
        return;
    if (ov->seen->ram[pc] != ram[pc])
        ov->seen->behind = true;
    look(ov, ram, xram, false);
}

void overlays_wrote(const overlays_t *ov, uint16_t addr, uint8_t data)
{
    overlays_seen_t *seen = ov->seen;
    if (!seen || !seen->marks[addr] || seen->ram[addr] == data)
        return;
    const uint8_t was = seen->ram[addr];
    for (int i = 0; i < ov->count; i++)
    {
        overlay_t *o = &ov->at[i];
        /* One whose byte comes to say that it is there has arrived, though
         * no look may see the time when it was not. */
        if (o->tested && !o->test_xram && o->test_addr == addr)
            o->arrived += passes(o, data) && !passes(o, was);
        if (o->xram || addr < o->start || addr >= o->end)
            continue;
        for (int k = 0; k < o->nparts; k++)
        {
            const overlay_part_t *part = &o->parts[k];
            if (part->xram || addr < part->addr || addr - part->addr >= (int)part->size)
                continue;
            const uint8_t byte = part->bytes[addr - part->addr];
            if (o->count == OVERLAY_COUNT_EXACT)
            {
                const uint32_t more = (uint32_t)(byte == data) - (uint32_t)(byte == was);
                o->same += more;
                o->rom_same += part->rom ? more : 0;
            }
            else if (byte == data)
                o->count = OVERLAY_COUNT_STALE;
        }
    }
    seen->ram[addr] = data;
    seen->changed = true;
}
