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
                             .overlay = found->overlay, .code = found->code, .has_size = found->has_size,
                             .size = found->size, .place = found->place, .offset = found->offset};
    return value_symbol(found->has_value ? (uint16_t)found->value : 0, found->type, where);
}

bool names_memory(value_pool_t *pool, const char *name, size_t len, value_t *out)
{
    const bool in_xram = len == 4 && !memcmp(name, "XRAM", 4);
    if (!in_xram && (len != 3 || memcmp(name, "RAM", 3)))
        return false;
    const program_value_t all = {.has_value = true, .xram = in_xram, .overlay = OVERLAY_NONE, .has_size = true, .size = 0x10000};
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

/* ---------------- a declaration ---------------- */

/* Adds to a text, as far as it goes. */
#define NAMES_ADD(text, ...) snprintf(text + strlen(text), sizeof text - strlen(text), __VA_ARGS__)

/* Where it is, and what else is known. */
static void names_comment(const value_t *v, bool known, char *out, size_t size)
{
    char text[256] = "";
    uint32_t bytes;
    const overlays_t *ov = program_overlays();
    const value_place_t *where = v->where;
    /* An overlay is not in itself. */
    const bool itself = where->overlay >= 0 && !known && strlen(ov->at[where->overlay].name) == where->len &&
                        !memcmp(ov->at[where->overlay].name, where->name, where->len);
    const int in = itself ? ov->at[where->overlay].parent : where->overlay;
    if (where->there)
        NAMES_ADD(text, where->xram ? "XRAM+$%04X" : "$%04X", (unsigned)v->bits);
    else
        NAMES_ADD(text, "not in %s", value_missing(v));
    if (in >= 0)
        NAMES_ADD(text, " in %s", ov->at[in].name);
    if (!known && !where->code && class_size(v, &bytes))
        NAMES_ADD(text, ", %u byte%s", (unsigned)bytes, bytes == 1 ? "" : "s");
    if (!overlays_visible(ov, where->overlay))
        NAMES_ADD(text, ", not loaded");
    snprintf(out, size, "%s", text);
}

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

static const char *names_filled(value_pool_t *pool, const dtype_t *type, const value_t *v);

/* The value as it is in the parentheses of a class: 5, [1, 2], (1, 2), and a union by its
 * longest part. */
static const char *names_inside(value_pool_t *pool, const dtype_t *type, const value_t *v)
{
    const bool array = dwarf_type_kind(type) == DW_KIND_ARRAY;
    if (v->kind != VALUE_LIST && v->kind != VALUE_TUPLE)
        return value_python(pool, v);
    if (dwarf_type_kind(type) == DW_KIND_UNION)
        return names_filled(pool, type, v);
    const char **texts = value_alloc(pool, v->count * sizeof *texts), *name;
    for (size_t i = 0; i < v->count; i++)
        texts[i] = names_inside(pool, array ? dwarf_type_row(type) : class_field(type, i, &name), &v->list[i]);
    return names_join(pool, array ? "[" : "(", texts, v->count, array ? "]" : v->count == 1 ? ",)" : ")");
}

/* The value as its class makes it: uint8(5), Enemy([(1, 2), (3, 4)]), Enemy(1, 2), Event(word=5). */
static const char *names_filled(value_pool_t *pool, const dtype_t *type, const value_t *v)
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
        inside = names_inside(pool, part, &v->list[best]);
        inside = names_join(pool, names_join(pool, name, NULL, 0, "="), &inside, 1, "");
    }
    else
    {
        inside = names_inside(pool, type, v);
        /* A tuple has the parentheses already. */
        if (v->kind == VALUE_TUPLE && v->count != 1)
            return names_join(pool, class, &inside, 1, "");
        if (v->kind == VALUE_TUPLE)
            inside = names_inside(pool, class_field(type, 0, &name), &v->list[0]);
    }
    const char *before = names_join(pool, class, NULL, 0, "(");
    return names_join(pool, before, &inside, 1, ")");
}

const char *names_declared(value_pool_t *pool, const value_t *v)
{
    uint32_t bytes;
    char comment[256];
    if (v->kind == VALUE_CLASS)
    {
        const char *name = class_text(pool, v->type);
        const size_t size = strlen(name) + 32;
        char *text = value_alloc(pool, size);
        class_size(v, &bytes);
        snprintf(text, size, "%s  # %u byte%s", name, (unsigned)bytes, bytes == 1 ? "" : "s");
        return text;
    }
    if (v->kind != VALUE_SYMBOL || !v->where->name)
        return NULL;
    program_look();
    value_t at;
    const bool known = class_known(v->type);
    const char *what = "";
    if (known)
        what = memory_read(pool, v, &at) == VALUE_OK ? names_filled(pool, v->type, &at) : class_text(pool, v->type);
    names_comment(v, known, comment, sizeof comment);
    const size_t size = v->where->len + strlen(what) + strlen(comment) + sizeof ": " + sizeof "  # ";
    char *text = value_alloc(pool, size);
    snprintf(text, size, "%.*s:%s%s  # %s", (int)v->where->len, v->where->name, *what ? " " : "", what, comment);
    return text;
}
