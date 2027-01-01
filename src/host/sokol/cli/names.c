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

/* What is in all the dimensions of an array. */
static const dtype_t *names_base(const dtype_t *type)
{
    while (dwarf_type_kind(type) == DW_KIND_ARRAY)
        type = dwarf_type_row(type);
    return type;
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
        const char *text = names_type(pool, names_base(type));
        for (; dwarf_type_kind(type) == DW_KIND_ARRAY && text; type = dwarf_type_row(type))
        {
            uint32_t count;
            text = dwarf_type_count(type, &count) ? names_text(pool, "%s[%u]", text, (unsigned)count)
                                                  : names_text(pool, "%s[]", text);
        }
        return text;
    }
    return dwarf_type_plain(type);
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
        uint32_t count;
        const dtype_t *row = dwarf_type_row(type);
        if (!dwarf_type_count(type, &count) || names_only_size(names_base(type)))
            return value_none();
        value_t *list = value_alloc(w->pool, count * sizeof *list);
        for (uint32_t i = 0; i < count; i++)
            list[i] = names_value(w, row, offset + i * dwarf_type_size(row));
        return value_list(list, count);
    }
    case DW_KIND_STRUCT:
    case DW_KIND_UNION:
    {
        value_entry_t *members = value_alloc(w->pool, names_members(w, type, offset, NULL) * sizeof *members);
        return value_hash(dwarf_type_plain(type), members, names_members(w, type, offset, members), false);
    }
    default:
        return value_none();
    }
}

/* What is known about a name, in the order that it is shown. */
enum { NAMES_ADDR, NAMES_SIZE, NAMES_TYPE, NAMES_VAL, NAMES_OVERLAY, NAMES_MEMORY, NAMES_COUNT };

static names_where_t names_where(value_pool_t *pool, const program_value_t *found)
{
    return (names_where_t){pool, &found->place, found->xram};
}

/* The entries of a name that is no constant, with its value only when that is asked for. */
static value_entry_t *names_entries(value_pool_t *pool, const program_value_t *found, bool val)
{
    const overlays_t *ov = program_overlays();
    const char *type = found->function ? "function" : found->type ? names_type(pool, found->type) : found->made;
    const names_where_t where = names_where(pool, found);
    value_entry_t *entries = value_alloc(pool, NAMES_COUNT * sizeof *entries);
    program_look();
    const bool there = val && type && found->type && !found->function && overlays_visible(ov, found->overlay);
    entries[NAMES_ADDR] = (value_entry_t){"addr", -1, found->has_value ? value_number(found->value) : value_none()};
    entries[NAMES_SIZE] = (value_entry_t){"size", -1, found->has_size ? value_unsigned(found->size) : value_none()};
    entries[NAMES_TYPE] = (value_entry_t){"type", -1, type ? value_string(type) : value_none()};
    entries[NAMES_VAL] = (value_entry_t){"val", -1, there ? names_value(&where, found->type, found->offset) : value_none()};
    entries[NAMES_OVERLAY] = (value_entry_t){
        "overlay", -1, found->overlay >= 0 ? value_string(ov->at[found->overlay].name) : value_none()};
    entries[NAMES_MEMORY] = (value_entry_t){"memory", -1, value_string("xram")};
    return entries;
}

static bool names_find(value_pool_t *pool, program_form_t form, const char *name, size_t len, program_value_t *found)
{
    return program_look_up(form, name, len, found, pool->why, sizeof pool->why);
}

value_status_t names_describe(value_pool_t *pool, const char *name, size_t len, value_t *out)
{
    program_value_t found;
    if (!names_find(pool, PROGRAM_NAME, name, len, &found))
        return VALUE_NAME;
    *out = found.define ? value_number(found.value)
                        : value_hash("name", names_entries(pool, &found, true), NAMES_COUNT - !found.xram, false);
    return VALUE_OK;
}

static value_status_t names_no_type(value_pool_t *pool, const char *name, size_t len)
{
    return value_fail(pool, VALUE_TYPE, "'%.*s' has no type", (int)len, name);
}

value_status_t names_lookup(value_pool_t *pool, expr_form_t form, const char *name, size_t len, value_t *out,
                            expr_origin_t *origin)
{
    program_value_t found;
    if (form == EXPR_NAME || form == EXPR_LEN)
    {
        if (!names_find(pool, form == EXPR_NAME ? PROGRAM_VALUE : PROGRAM_LEN, name, len, &found))
            return VALUE_NAME;
        *out = value_number(found.value);
        if (found.address)
            *origin = (expr_origin_t){name, len, found.xram, found.overlay};
        return VALUE_OK;
    }
    /* Names that are not the same can have the same size. */
    if (form == EXPR_SIZE && names_find(pool, PROGRAM_SIZE, name, len, &found))
    {
        *out = value_number(found.value);
        return VALUE_OK;
    }
    if (!names_find(pool, PROGRAM_NAME, name, len, &found))
        return VALUE_NAME;
    if (found.define)
    {
        *out = form == EXPR_VAL ? value_number(found.value) : value_none();
        return VALUE_OK;
    }
    static const int parts[] = {[EXPR_ADDR] = NAMES_ADDR, [EXPR_SIZE] = NAMES_SIZE, [EXPR_TYPE] = NAMES_TYPE,
                                [EXPR_VAL] = NAMES_VAL, [EXPR_OVERLAY] = NAMES_OVERLAY};
    const value_entry_t *entries = names_entries(pool, &found, form == EXPR_VAL);
    *out = entries[parts[form]].value;
    if (found.address && (form == EXPR_ADDR || form == EXPR_VAL))
        *origin = (expr_origin_t){name, len, found.xram, found.overlay};
    if (form != EXPR_VAL)
        return VALUE_OK;
    if (found.made)
        return VALUE_OK;
    return entries[NAMES_TYPE].value.kind == VALUE_NONE ? names_no_type(pool, name, len)
                                                        : memory_loaded(pool, found.overlay);
}

/* ---------------- val(name) = ---------------- */

/* A name that is changed, for one that looks at all of it first and then does it. */
typedef struct
{
    names_where_t in;
    expr_origin_t origin;
    bool write;
} names_change_t;

static value_status_t names_change_number(const names_change_t *c, const dtype_t *type, uint32_t offset, const value_t *v)
{
    value_pool_t *pool = c->in.pool;
    const int encoding = dwarf_type_encoding(type);
    const uint32_t extent = dwarf_type_extent(type);
    int at;
    const int field = dwarf_type_bits(type, &at);
    const int bits = field ? field : encoding == DW_ATE_boolean ? 1 : 8 * (int)extent;
    /* An enum has the numbers of its names, and those of its size. */
    const bool is_signed = encoding == DW_ATE_signed || encoding == DW_ATE_signed_char ||
                           (v->negative && dwarf_type_enum_name(type, (int64_t)v->bits));
    value_status_t status = memory_fits(pool, names_type(pool, type), bits, is_signed, v);
    if (status != VALUE_OK)
        return status;
    uint16_t addr;
    if (!dwarf_place_at(c->in.place, offset, extent, &addr))
        return value_fail(pool, VALUE_REFUSED, "'%.*s' is not in memory as it is declared", (int)c->origin.len,
                          c->origin.name);
    const expr_place_t place = {.size = (int)extent, .addr = addr, .origin = c->origin};
    value_t all;
    status = memory_read(pool, &place, &all);
    if (status != VALUE_OK || !c->write)
        return status;
    const uint64_t mask = UINT64_MAX >> (64 - bits) << (field ? at : 0);
    const value_t to = value_unsigned((field ? all.bits & ~mask : 0) | (v->bits << (field ? at : 0) & mask));
    return memory_write(pool, &place, &to);
}

static value_status_t names_change(const names_change_t *c, const dtype_t *type, uint32_t offset, const value_t *v)
{
    value_pool_t *pool = c->in.pool;
    const dw_kind_t kind = dwarf_type_kind(type);
    value_status_t status = VALUE_OK;
    if (names_type(pool, type) == NULL)
        return names_no_type(pool, c->origin.name, c->origin.len);
    if (kind == DW_KIND_STRUCT || kind == DW_KIND_UNION)
        return value_fail(pool, VALUE_TYPE, "cannot assign to a whole struct: '%.*s'", (int)c->origin.len, c->origin.name);
    if (kind == DW_KIND_ARRAY)
    {
        uint32_t count;
        const dtype_t *row = dwarf_type_row(type);
        if (!dwarf_type_count(type, &count))
            return value_fail(pool, VALUE_TYPE, "'%.*s' has no count", (int)c->origin.len, c->origin.name);
        if (v->kind != VALUE_LIST)
            return value_fail(pool, VALUE_TYPE, "expected a list of %u, not '%s'", (unsigned)count, value_type(v));
        if (v->count > count)
            return value_fail(pool, VALUE_RANGE, "expected at most %u elements, got %zu", (unsigned)count, v->count);
        for (size_t i = 0; i < v->count && status == VALUE_OK; i++)
            status = names_change(c, row, offset + (uint32_t)i * dwarf_type_size(row), &v->list[i]);
        return status;
    }
    if ((kind != DW_KIND_BASE && kind != DW_KIND_POINTER && kind != DW_KIND_ENUM) ||
        dwarf_type_encoding(type) == DW_ATE_float || !dwarf_type_extent(type) || dwarf_type_extent(type) > 8)
        return value_fail(pool, VALUE_TYPE, "cannot assign to 'val(%.*s)'", (int)c->origin.len, c->origin.name);
    return names_change_number(c, type, offset, v);
}

value_status_t names_assign(value_pool_t *pool, const char *name, size_t len, const value_t *value)
{
    program_value_t found;
    if (!names_find(pool, PROGRAM_NAME, name, len, &found))
        return VALUE_NAME;
    if (found.define || found.function || found.made)
        return value_fail(pool, VALUE_TYPE, "cannot assign to 'val(%.*s)'", (int)len, name);
    if (!found.type)
        return names_no_type(pool, name, len);
    names_change_t change = {names_where(pool, &found), {name, len, found.xram, found.overlay}, false};
    value_status_t status = memory_loaded(pool, found.overlay);
    for (int pass = 0; pass < 2 && status == VALUE_OK; pass++)
    {
        change.write = pass == 1;
        status = names_change(&change, found.type, found.offset, value);
    }
    return status;
}
