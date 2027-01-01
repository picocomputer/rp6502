/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/names.h"
#include "host/sokol/cli/memory.h"
#include "core/dap/program.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static const char *names_text(value_pool_t *pool, const char *fmt, ...)
{
    va_list ap, again;
    va_start(ap, fmt);
    va_copy(again, ap);
    const int len = vsnprintf(NULL, 0, fmt, ap);
    char *text = value_alloc(pool, (size_t)len + 1);
    vsnprintf(text, (size_t)len + 1, fmt, again);
    va_end(again);
    va_end(ap);
    return text;
}

/* rp6502.py makes byte, word and dword of the sizes of cc65 and of assembly without a
 * type, and a struct without members of a struct of cc65. No compiler has a base type
 * with such a name. */
static bool names_only_size(const dtype_t *type)
{
    if (dwarf_type_kind(type) == DW_KIND_STRUCT)
        return !dwarf_type_member_count(type);
    const char *name = dwarf_type_name(type);
    return dwarf_type_kind(type) == DW_KIND_BASE &&
           (!strcmp(name, "byte") || !strcmp(name, "word") || !strcmp(name, "dword"));
}

static bool names_integer(const dtype_t *type)
{
    const int encoding = dwarf_type_encoding(type);
    return encoding == DW_ATE_signed || encoding == DW_ATE_signed_char || encoding == DW_ATE_unsigned ||
           encoding == DW_ATE_unsigned_char;
}

/* The name of a type, with our own names for numbers. NULL when only its size is
 * known. */
static const char *names_type(value_pool_t *pool, const dtype_t *type)
{
    if (names_only_size(type))
        return NULL;
    if (dwarf_type_kind(type) == DW_KIND_BASE && names_integer(type))
    {
        const int encoding = dwarf_type_encoding(type);
        return names_text(pool, "%sint%u", encoding == DW_ATE_unsigned || encoding == DW_ATE_unsigned_char ? "u" : "",
                          (unsigned)dwarf_type_size(type) * 8);
    }
    if (dwarf_type_kind(type) == DW_KIND_ARRAY)
    {
        const uint32_t *dims;
        const int ndims = dwarf_type_dimensions(type, &dims);
        const char *text = names_type(pool, dwarf_type_element(type, NULL));
        for (int i = 0; i < ndims && text; i++)
            text = dims[i] ? names_text(pool, "%s[%u]", text, (unsigned)dims[i]) : names_text(pool, "%s[]", text);
        return text;
    }
    /* A struct without a name has only the word. */
    const char *name = dwarf_type_name(type);
    size_t len = strlen(name);
    while (len && name[len - 1] == ' ')
        len--;
    return names_text(pool, "%.*s", (int)len, name);
}

typedef struct
{
    value_pool_t *pool;
    const dwarf_place_t *place;
    bool xram;
} names_where_t;

static value_t names_value(const names_where_t *w, const dtype_t *type, uint32_t offset);

static value_t names_number(const names_where_t *w, const dtype_t *type, uint32_t offset)
{
    uint16_t addr;
    uint8_t data[8] = {0};
    const uint32_t size = dwarf_type_extent(type);
    const int encoding = dwarf_type_encoding(type);
    if (names_only_size(type) || encoding == DW_ATE_float || !size || size > sizeof data ||
        !dwarf_place_at(w->place, offset, size, &addr))
        return value_none();
    for (uint32_t i = 0; i < size; i++)
        if (!memory_peek(w->xram, (uint16_t)(addr + i), &data[i]))
            return value_none();
    bool is_signed = encoding == DW_ATE_signed || encoding == DW_ATE_signed_char;
    int at;
    const int bits = dwarf_type_bits(type, &at);
    if (bits)
    {
        value_t v = value_from_memory(data, (int)size, false);
        v.bits = v.bits >> at & UINT64_MAX >> (64 - bits);
        v.negative = is_signed && v.bits >> (bits - 1);
        if (v.negative && bits < 64)
            v.bits |= UINT64_MAX << bits;
        return v;
    }
    if (dwarf_type_kind(type) == DW_KIND_ENUM)
    {
        const value_t v = value_from_memory(data, (int)size, true);
        is_signed = v.negative && dwarf_type_enum_name(type, (int64_t)v.bits);
    }
    return value_from_memory(data, (int)size, is_signed);
}

static value_t names_array(const names_where_t *w, const dtype_t *element, const uint32_t *dims, int ndims,
                           uint32_t offset)
{
    if (!ndims)
        return names_value(w, element, offset);
    uint32_t step = dwarf_type_size(element);
    for (int i = 1; i < ndims; i++)
        step *= dims[i];
    value_t *list = value_alloc(w->pool, dims[0] * sizeof *list);
    for (uint32_t i = 0; i < dims[0]; i++)
        list[i] = names_array(w, element, dims + 1, ndims - 1, offset + i * step);
    return value_list(list, dims[0]);
}

/* The members of a struct, with those of what has no name in it. */
static size_t names_members(const names_where_t *w, const dtype_t *type, uint32_t offset, value_entry_t *out)
{
    size_t n = 0;
    for (int i = 0; i < dwarf_type_member_count(type); i++)
    {
        const char *name;
        uint32_t at;
        const dtype_t *member;
        dwarf_type_member(type, i, &name, &at, &member);
        if (!*name)
            n += names_members(w, member, offset + at, out ? out + n : NULL);
        else if (out)
            out[n++] = (value_entry_t){name, -1, names_value(w, member, offset + at)};
        else
            n++;
    }
    return n;
}

/* None for what is no number, or nowhere. */
static value_t names_value(const names_where_t *w, const dtype_t *type, uint32_t offset)
{
    switch (dwarf_type_kind(type))
    {
    case DW_KIND_BASE:
    case DW_KIND_POINTER:
    case DW_KIND_ENUM:
        return names_number(w, type, offset);
    case DW_KIND_ARRAY:
    {
        const uint32_t *dims;
        const int ndims = dwarf_type_dimensions(type, &dims);
        for (int i = 0; i < ndims; i++)
            if (!dims[i])
                return value_none();
        if (names_only_size(dwarf_type_element(type, NULL)))
            return value_none();
        return names_array(w, dwarf_type_element(type, NULL), dims, ndims, offset);
    }
    case DW_KIND_STRUCT:
    case DW_KIND_UNION:
    {
        value_entry_t *members = value_alloc(w->pool, names_members(w, type, offset, NULL) * sizeof *members);
        return value_hash("struct", members, names_members(w, type, offset, members), false);
    }
    default:
        return value_none();
    }
}

value_status_t names_describe(value_pool_t *pool, const char *name, size_t len, value_t *out)
{
    program_value_t found;
    if (!program_look_up(PROGRAM_NAME, name, len, &found, pool->why, sizeof pool->why))
        return VALUE_NAME;
    if (found.define)
    {
        *out = value_number(found.value);
        return VALUE_OK;
    }
    const overlays_t *ov = program_overlays();
    program_look();
    const char *type = found.function ? "function" : found.type ? names_type(pool, found.type) : NULL;
    value_entry_t *entries = value_alloc(pool, 6 * sizeof *entries);
    size_t n = 0;
    entries[n++] = (value_entry_t){"address", -1, found.has_value ? value_number(found.value) : value_none()};
    if (!type && found.size)
        entries[n++] = (value_entry_t){"size", -1, value_unsigned(found.size)};
    entries[n++] = (value_entry_t){"type", -1, type ? value_string(type) : value_none()};
    if (type && !found.function)
    {
        const names_where_t where = {pool, &found.place, found.xram};
        entries[n++] = (value_entry_t){"value", -1, overlays_visible(ov, found.overlay)
                                                        ? names_value(&where, found.type, found.offset)
                                                        : value_none()};
    }
    if (found.xram)
        entries[n++] = (value_entry_t){"memory", -1, value_string("xram")};
    if (found.overlay >= 0)
        entries[n++] = (value_entry_t){"overlay", -1, value_string(ov->at[found.overlay].name)};
    *out = value_hash("name", entries, n, false);
    return VALUE_OK;
}
