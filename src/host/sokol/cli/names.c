/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/names.h"
#include "host/sokol/cli/class.h"
#include "host/sokol/cli/memory.h"
#include <stdio.h>
#include <string.h>

value_t names_value(value_pool_t *pool, const program_value_t *found, const char *name, size_t len)
{
    if (found->is_class)
        return value_class(found->type);
    if (found->define)
    {
        value_t v = value_number(found->value);
        v.type = found->type;
        return v;
    }
    value_place_t *where = value_alloc(pool, sizeof *where);
    *where = (value_place_t){.name = name, .len = len, .there = found->has_value, .xram = found->xram,
                             .overlay = found->overlay, .code = found->code, .made = found->made, .has_size = found->has_size,
                             .size = found->size, .place = found->place, .offset = found->offset};
    return value_symbol(found->has_value ? (uint16_t)found->value : 0, found->type, where);
}

bool names_memory(value_pool_t *pool, const char *name, size_t len, value_t *out)
{
    const bool in_xram = len == 4 && !memcmp(name, "XRAM", 4);
    if (!in_xram && (len != 3 || memcmp(name, "RAM", 3)))
        return false;
    const program_value_t all = {.has_value = true, .made = true, .xram = in_xram, .overlay = OVERLAY_NONE, .has_size = true, .size = 0x10000};
    *out = names_value(pool, &all, name, len);
    return true;
}

value_status_t names_lookup(value_pool_t *pool, const char *name, size_t len, bool size, value_t *out)
{
    program_value_t found;
    if (names_memory(pool, name, len, out))
        return VALUE_OK;
    if (program_look_up(name, len, &found, pool->why, sizeof pool->why))
    {
        *out = names_value(pool, &found, name, len);
        return VALUE_OK;
    }
    /* Names that are not the same can have the same size. */
    found = (program_value_t){.overlay = OVERLAY_NONE, .has_size = true};
    if (!size || !program_size(name, len, &found.size, pool->why, sizeof pool->why))
        return VALUE_NAME;
    *out = names_value(pool, &found, name, len);
    return VALUE_OK;
}

/* ---------------- as Python shows an object ---------------- */

/* So many elements of a list are shown where there is little room, and ... for the others. */
#define NAMES_FEW 8

/* A text in front of the texts of so many values, a comma between two, and one after them. */
static const char *names_join(value_pool_t *pool, const char *before, const char *const *texts, size_t count, const char *after)
{
    size_t size = strlen(before) + strlen(after) + 1;
    for (size_t i = 0; i < count; i++)
        size += strlen(texts[i]) + 2;
    char *text = value_alloc(pool, size), *end = text + sprintf(text, "%s", before);
    for (size_t i = 0; i < count; i++)
        end += sprintf(end, "%s%s", i ? ", " : "", texts[i]);
    strcpy(end, after);
    return text;
}

static const char *names_filled(value_pool_t *pool, const dtype_t *type, const value_t *v, bool few);

/* The value as it is in the parentheses of a class: 5, [1, 2], (1, 2), and a union by its
 * longest part. */
static const char *names_inside(value_pool_t *pool, const dtype_t *type, const value_t *v, bool few)
{
    const bool array = dwarf_type_kind(type) == DW_KIND_ARRAY;
    if (v->kind != VALUE_LIST && v->kind != VALUE_TUPLE)
        return value_python(pool, v);
    if (dwarf_type_kind(type) == DW_KIND_UNION)
        return names_filled(pool, type, v, few);
    const bool cut = few && array && v->count > NAMES_FEW;
    const size_t count = cut ? NAMES_FEW : v->count;
    const char **texts = value_alloc(pool, (count + 1) * sizeof *texts), *name;
    for (size_t i = 0; i < count; i++)
        texts[i] = names_inside(pool, array ? dwarf_type_row(type) : class_field(type, i, &name), &v->list[i], few);
    texts[count] = "...";
    return names_join(pool, array ? "[" : "(", texts, count + cut, array ? "]" : v->count == 1 ? ",)" : ")");
}

/* The value as its class makes it: uint8(5), Enemy([(1, 2), (3, 4)]), Enemy(1, 2), Event(word=5). */
static const char *names_filled(value_pool_t *pool, const dtype_t *type, const value_t *v, bool few)
{
    const dtype_t *of = type;
    while (dwarf_type_kind(of) == DW_KIND_ARRAY)
        of = dwarf_type_row(of);
    const char *class = class_text(pool, of), *inside, *name = NULL;
    if (dwarf_type_kind(type) == DW_KIND_UNION)
    {
        uint32_t most = 0, size;
        const dtype_t *part;
        size_t best = 0;
        for (size_t i = 0; (part = class_field(type, i, &name)) != NULL; i++)
            if (dwarf_type_measure(part, &size) && size > most)
                most = size, best = i;
        part = class_field(type, best, &name);
        inside = names_inside(pool, part, &v->list[best], few);
        inside = names_join(pool, names_join(pool, name, NULL, 0, "="), &inside, 1, "");
    }
    else
    {
        inside = names_inside(pool, type, v, few);
        /* A tuple has the parentheses already. */
        if (v->kind == VALUE_TUPLE && v->count != 1)
            return names_join(pool, class, &inside, 1, "");
        if (v->kind == VALUE_TUPLE)
            inside = names_inside(pool, class_field(type, 0, &name), &v->list[0], few);
    }
    const char *before = names_join(pool, class, NULL, 0, "(");
    return names_join(pool, before, &inside, 1, ")");
}

const char *names_contents(value_pool_t *pool, const value_t *v, bool few)
{
    value_t at = *v, got;
    uint32_t count;
    if (v->kind != VALUE_SYMBOL || !class_known(v->type))
        return NULL;
    /* Of a long array no more is read than is shown. */
    if (few && dwarf_type_kind(v->type) == DW_KIND_ARRAY && dwarf_type_count(v->type, &count) && count > NAMES_FEW)
        at.type = class_several(pool, dwarf_type_row(v->type), NAMES_FEW + 1);
    return memory_read(pool, &at, &got) == VALUE_OK ? names_filled(pool, at.type, &got, few) : NULL;
}

/* Adds to a text, as far as it goes. */
#define NAMES_ADD(text, ...) snprintf(text + strlen(text), sizeof text - strlen(text), __VA_ARGS__)

const char *names_shown(value_pool_t *pool, const value_t *v, bool named, bool few)
{
    const overlays_t *ov = program_overlays();
    const value_place_t *where = v->where;
    uint32_t bytes;
    if (v->kind == VALUE_CLASS)
    {
        const char *class = class_text(pool, v->type);
        return names_join(pool, "<class '", &class, 1, "'>");
    }
    if (v->kind != VALUE_SYMBOL || !where->name)
        return NULL;
    program_look();
    const char *name, *parts[6];
    size_t count = 0;
    char address[32] = "address=None", size[32] = "", overlay[300] = "";
    if (named)
    {
        value_t text = value_text(where->name, where->len);
        name = value_python(pool, &text);
        parts[count++] = names_join(pool, "name=", &name, 1, "");
    }
    if (where->there)
        snprintf(address, sizeof address, "address=%s0x%04X", where->xram ? "XRAM+" : "", (unsigned)v->bits);
    parts[count++] = address;
    const bool known = class_known(v->type), there = overlays_visible(ov, where->overlay);
    const char *contents = known ? names_contents(pool, v, few) : NULL, *class = known ? class_text(pool, v->type) : NULL;
    if (contents)
        parts[count++] = names_join(pool, "value=", &contents, 1, "");
    else if (known)
        parts[count++] = names_join(pool, "type=", &class, 1, "");
    else if (!where->code && class_size(v, &bytes))
    {
        snprintf(size, sizeof size, "size=%u", (unsigned)bytes);
        parts[count++] = size;
    }
    /* An overlay is not in itself. */
    const bool itself = where->overlay >= 0 && where->made && strlen(ov->at[where->overlay].name) == where->len &&
                        !memcmp(ov->at[where->overlay].name, where->name, where->len);
    const int in = itself ? ov->at[where->overlay].parent : where->overlay;
    if (in >= 0)
    {
        NAMES_ADD(overlay, "overlay=\"%s\"", ov->at[in].name);
        parts[count++] = overlay;
    }
    if (!there)
        parts[count++] = "loaded=False";
    return names_join(pool, where->made ? "Segment(" : "Symbol(", parts, count, ")");
}
