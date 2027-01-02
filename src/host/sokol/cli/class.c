/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/class.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---------------- what a class is ---------------- */

static const char *class_format(value_pool_t *pool, const char *fmt, ...)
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

static bool class_signed(const dtype_t *type)
{
    const int encoding = dwarf_type_encoding(type);
    return encoding == DW_ATE_signed || encoding == DW_ATE_signed_char;
}

static bool class_integer(const dtype_t *type)
{
    const int encoding = dwarf_type_encoding(type);
    return dwarf_type_kind(type) == DW_KIND_BASE &&
           (class_signed(type) || encoding == DW_ATE_unsigned || encoding == DW_ATE_unsigned_char);
}

static bool class_struct(const dtype_t *type)
{
    return dwarf_type_kind(type) == DW_KIND_STRUCT || dwarf_type_kind(type) == DW_KIND_UNION;
}

/* A number of C has our own name. */
const char *class_text(value_pool_t *pool, const dtype_t *type)
{
    if (class_integer(type))
        return class_format(pool, "%sint%u", class_signed(type) ? "" : "u", (unsigned)dwarf_type_size(type) * 8);
    if (dwarf_type_kind(type) == DW_KIND_ARRAY)
    {
        uint32_t count;
        const char *row = class_text(pool, dwarf_type_row(type));
        return dwarf_type_count(type, &count) ? class_format(pool, "%s * %u", row, (unsigned)count)
                                              : class_format(pool, "%s[]", row);
    }
    return dwarf_type_plain(type);
}

bool class_known(const dtype_t *type)
{
    while (dwarf_type_kind(type) == DW_KIND_ARRAY)
        type = dwarf_type_row(type);
    const dw_kind_t kind = dwarf_type_kind(type);
    return kind != DW_KIND_UNKNOWN && kind != DW_KIND_VOID && kind != DW_KIND_FUNC && !dwarf_type_only_size(type);
}

bool class_same(const dtype_t *a, const dtype_t *b)
{
    uint32_t m, n;
    if (dwarf_type_kind(a) != dwarf_type_kind(b) || dwarf_type_size(a) != dwarf_type_size(b))
        return false;
    if (dwarf_type_kind(a) == DW_KIND_ARRAY)
        return dwarf_type_count(a, &m) == dwarf_type_count(b, &n) && m == n && class_same(dwarf_type_row(a), dwarf_type_row(b));
    if (class_integer(a) && class_integer(b))
        return class_signed(a) == class_signed(b);
    return !strcmp(dwarf_type_plain(a), dwarf_type_plain(b));
}

const dtype_t *class_number(const char *name, size_t len)
{
    for (int i = 0; i < 16; i++)
    {
        const dtype_t *type = dwarf_type_number(i % 8 + 1, i >= 8);
        if (strlen(dwarf_type_plain(type)) == len && !memcmp(dwarf_type_plain(type), name, len))
            return type;
    }
    return NULL;
}

/* How many parts a struct has, with those of what has no name in it. */
static size_t class_count(const dtype_t *type)
{
    size_t n = 0;
    for (int i = 0; i < dwarf_type_member_count(type); i++)
    {
        const char *name;
        const dtype_t *member;
        dwarf_type_member(type, i, &name, NULL, &member);
        n += *name ? 1 : class_count(member);
    }
    return n;
}

/* One of them, and where it is. */
static const dtype_t *class_member(const dtype_t *type, size_t index, const char **name, uint32_t *offset)
{
    for (int i = 0; i < dwarf_type_member_count(type); i++)
    {
        uint32_t at;
        const dtype_t *member;
        dwarf_type_member(type, i, name, &at, &member);
        const size_t n = **name ? 1 : class_count(member);
        if (index < n)
        {
            *offset += at;
            return **name ? member : class_member(member, index, name, offset);
        }
        index -= n;
    }
    return NULL;
}

const dtype_t *class_field(const dtype_t *type, size_t index, const char **name)
{
    uint32_t offset = 0;
    return class_member(type, index, name, &offset);
}

/* ---------------- what leads on ---------------- */

static void *class_room(void *pool, size_t size) { return value_alloc(pool, size); }

const dtype_t *class_several(value_pool_t *pool, const dtype_t *type, size_t count)
{
    /* No memory has as many as what is cut. */
    return dwarf_type_array(type, count > 0x10000 ? 0x10001 : (uint32_t)count, class_room, pool);
}

value_status_t class_array(value_pool_t *pool, value_t *v, const value_t *count)
{
    int64_t n;
    uint32_t each;
    const value_status_t status = value_in_range(pool, "count", count, 0, 0x10000, &n);
    if (status != VALUE_OK)
        return status;
    const dtype_t *row = v->type;
    if (dwarf_type_count(row, &each))
    {
        n *= each;
        row = dwarf_type_row(row);
    }
    v->type = class_several(pool, row, (size_t)n);
    return VALUE_OK;
}

/* What is at an offset in a symbol, and its name with more after it. */
static value_t class_moved(value_pool_t *pool, const value_t *v, const dtype_t *type, uint32_t offset, const char *more)
{
    const value_place_t *from = v->where;
    value_place_t *to = value_alloc(pool, sizeof *to);
    value_t at = value_symbol(0, type, to);
    at.bits = from->there ? v->bits + offset : 0;
    *to = *from;
    if (from->name)
    {
        to->name = class_format(pool, "%.*s%s", (int)from->len, from->name, more);
        to->len = strlen(to->name);
    }
    to->offset += offset;
    uint16_t addr;
    if (!from->there && dwarf_place_at(&from->place, to->offset, dwarf_type_extent(type), &addr))
    {
        to->there = true;
        at.bits = addr;
    }
    return at;
}

static const char *class_name(value_pool_t *pool, const value_t *v)
{
    return v->kind == VALUE_SYMBOL && v->where->name ? class_format(pool, "%.*s", (int)v->where->len, v->where->name)
                                                     : value_shown(pool, v);
}

value_status_t class_element(value_pool_t *pool, value_t *v, const value_t *index)
{
    int64_t n;
    value_status_t status = value_as_number(pool, "index", index, &n);
    if (status != VALUE_OK && status != VALUE_RANGE)
        return status;
    if (dwarf_type_kind(v->type) != DW_KIND_ARRAY)
        return value_fail(pool, VALUE_TYPE, "'%s' is not an array", class_name(pool, v));
    /* One without a count can go on to the end of memory. No array has as many as what is
     * out of range. */
    uint32_t count, step;
    const dtype_t *row = dwarf_type_row(v->type);
    dwarf_type_measure(row, &step);
    const bool counted = dwarf_type_count(v->type, &count);
    const int64_t most = counted ? count : step ? 0x10000 / step : 0;
    if (status == VALUE_RANGE || n >= most || n < (counted ? -most : 0))
        return value_fail(pool, VALUE_INDEX, "list index out of range");
    const uint32_t offset = (uint32_t)(n < 0 ? n + most : n) * step;
    if (v->kind == VALUE_SYMBOL)
    {
        *v = class_moved(pool, v, row, offset, class_format(pool, "[%" PRId64 "]", n));
        return VALUE_OK;
    }
    *v = value_number((int64_t)v->bits + offset);
    v->type = row;
    return VALUE_OK;
}

bool class_part(value_pool_t *pool, value_t *v, const char *name, size_t len)
{
    const dtype_t *type = v->type;
    uint32_t offset = 0;
    if (v->kind == VALUE_TUPLE)
    {
        for (size_t i = 0; i < class_count(type); i++)
        {
            const char *part = NULL;
            class_member(type, i, &part, &offset);
            if (strlen(part) != len || memcmp(part, name, len))
                continue;
            *v = v->list[i];
            return true;
        }
        return false;
    }
    /* The first element of an array has the names. */
    while (v->kind != VALUE_CLASS && dwarf_type_kind(type) == DW_KIND_ARRAY)
        type = dwarf_type_row(type);
    if (!dwarf_type_find(type, name, len, &offset, &type))
        return false;
    if (v->kind == VALUE_SYMBOL)
    {
        *v = class_moved(pool, v, type, offset, class_format(pool, ".%.*s", (int)len, name));
        return true;
    }
    *v = value_number((v->kind == VALUE_CLASS ? 0 : (int64_t)v->bits) + offset);
    v->type = type;
    return true;
}

bool class_size(const value_t *v, uint32_t *size)
{
    *size = 0;
    if (v->type)
        return dwarf_type_measure(v->type, size);
    if (v->kind != VALUE_SYMBOL || !v->where->has_size)
        return false;
    *size = v->where->size;
    return true;
}

/* ---------------- from bytes ---------------- */

/* A number of up to 8 bytes, or the bits of a bit field. */
static bool class_is_number(const dtype_t *type)
{
    const dw_kind_t kind = dwarf_type_kind(type);
    const uint32_t size = dwarf_type_extent(type);
    return (kind == DW_KIND_BASE || kind == DW_KIND_POINTER || kind == DW_KIND_ENUM) && !dwarf_type_only_size(type) &&
           dwarf_type_encoding(type) != DW_ATE_float && size && size <= 8;
}

static value_t class_read_number(const class_bytes_t *at, const dtype_t *type, uint32_t offset)
{
    uint8_t data[8] = {0};
    const uint32_t size = dwarf_type_extent(type);
    if (!class_is_number(type) || !at->there(at, offset, size))
        return value_none();
    at->get(at, offset, size, data);
    int first;
    const int bits = dwarf_type_bits(type, &first);
    value_t v = value_from_memory(data, (int)size, class_signed(type) && !bits);
    if (bits)
    {
        v.bits = v.bits >> first & UINT64_MAX >> (64 - bits);
        v.negative = class_signed(type) && v.bits >> (bits - 1);
        if (v.negative && bits < 64)
            v.bits |= UINT64_MAX << bits;
    }
    else if (dwarf_type_kind(type) == DW_KIND_ENUM)
    {
        const value_t negative = value_from_memory(data, (int)size, true);
        if (negative.negative && dwarf_type_enum_name(type, (int64_t)negative.bits))
            v = negative;
    }
    v.type = type;
    return v;
}

static value_t class_read_at(value_pool_t *pool, const class_bytes_t *at, const dtype_t *type, uint32_t offset)
{
    if (!class_known(type))
        return value_none();
    if (class_struct(type))
    {
        const size_t count = class_count(type);
        value_t *parts = value_alloc(pool, count * sizeof *parts);
        for (size_t i = 0; i < count; i++)
        {
            const char *name;
            uint32_t in = offset;
            const dtype_t *member = class_member(type, i, &name, &in);
            parts[i] = class_read_at(pool, at, member, in);
        }
        return value_tuple(parts, count, type);
    }
    uint32_t count, step;
    if (dwarf_type_kind(type) != DW_KIND_ARRAY)
        return class_read_number(at, type, offset);
    if (!dwarf_type_count(type, &count))
        return value_none();
    const dtype_t *row = dwarf_type_row(type);
    dwarf_type_measure(row, &step);
    value_t *list = value_alloc(pool, count * sizeof *list);
    for (uint32_t i = 0; i < count; i++)
        list[i] = class_read_at(pool, at, row, offset + i * step);
    return value_list(list, count);
}

static value_status_t class_nowhere(value_pool_t *pool, const class_bytes_t *at)
{
    return value_fail(pool, VALUE_REFUSED, "'%s' is not in memory as it is declared", class_name(pool, at->symbol));
}

static value_status_t class_no_count(value_pool_t *pool, const dtype_t *type)
{
    return value_fail(pool, VALUE_TYPE, "'%s' has no count", class_text(pool, type));
}

value_status_t class_read(value_pool_t *pool, const class_bytes_t *at, const dtype_t *type, value_t *out)
{
    *out = class_read_at(pool, at, type, 0);
    if (out->kind != VALUE_NONE)
        return VALUE_OK;
    if (dwarf_type_kind(type) == DW_KIND_ARRAY)
        return class_no_count(pool, type);
    if (!class_is_number(type))
        return value_fail(pool, VALUE_TYPE, "cannot read '%s'", dwarf_type_plain(type));
    return class_nowhere(pool, at);
}

/* ---------------- to bytes ---------------- */

/* Whether a value is a number of so many bits. */
static value_status_t class_fits(value_pool_t *pool, const dtype_t *type, int bits, bool is_signed, const value_t *v)
{
    int64_t unused;
    value_status_t status = value_as_number(pool, "", v, &unused);
    if (status != VALUE_OK && status != VALUE_RANGE)
        return status;
    const uint64_t most = bits > is_signed ? UINT64_MAX >> (64 - bits + is_signed) : 0;
    if (v->negative ? is_signed && ~v->bits <= most : v->bits <= most)
        return VALUE_OK;
    char low[24] = "0", high[24] = "18446744073709551616";
    if (most < UINT64_MAX)
        snprintf(high, sizeof high, "%" PRIu64, most + 1);
    if (is_signed)
        snprintf(low, sizeof low, "-%s", high);
    return value_fail(pool, VALUE_RANGE, "%s must be in range(%s, %s), not %s", class_text(pool, type), low, high,
                      value_shown(pool, v));
}

/* Without commit it only looks whether it can. */
static value_status_t class_write_number(value_pool_t *pool, const class_bytes_t *at, const dtype_t *type, uint32_t offset,
                                         const value_t *v, bool commit)
{
    const uint32_t extent = dwarf_type_extent(type);
    int first;
    const int field = dwarf_type_bits(type, &first);
    const int bits = field ? field : dwarf_type_encoding(type) == DW_ATE_boolean ? 1 : 8 * (int)extent;
    /* An enum has the numbers of its names, and those of its size. */
    const bool is_signed = class_signed(type) || (v->negative && dwarf_type_enum_name(type, (int64_t)v->bits));
    const value_status_t status = class_fits(pool, type, bits, is_signed, v);
    if (status != VALUE_OK)
        return status;
    if (!at->there(at, offset, extent))
        return class_nowhere(pool, at);
    if (!commit)
        return VALUE_OK;
    uint8_t data[8] = {0};
    uint64_t all = v->bits;
    if (field)
    {
        const uint64_t mask = UINT64_MAX >> (64 - bits) << first;
        at->get(at, offset, extent, data);
        all = (value_from_memory(data, (int)extent, false).bits & ~mask) | (v->bits << first & mask);
    }
    for (uint32_t i = 0; i < extent; i++)
        data[i] = (uint8_t)(all >> (8 * i));
    at->put(at, offset, extent, data);
    return VALUE_OK;
}

static value_status_t class_write_at(value_pool_t *pool, const class_bytes_t *at, const dtype_t *type, uint32_t offset,
                                     const value_t *v, bool commit)
{
    value_status_t status = VALUE_OK;
    if (class_struct(type) && class_known(type))
    {
        /* A union is its first part, or all of them as it was read. */
        const size_t count = class_count(type);
        const bool first = dwarf_type_kind(type) == DW_KIND_UNION && v->count == 1;
        if (v->kind != VALUE_TUPLE)
            return value_fail(pool, VALUE_TYPE, "expected a tuple for '%s', not '%s'", class_text(pool, type), value_type(v));
        if (v->count != count && !first)
            return value_fail(pool, VALUE_TYPE, "'%s' has %zu field%s, not %zu", class_text(pool, type), count,
                              count == 1 ? "" : "s", v->count);
        for (size_t i = 0; i < v->count && status == VALUE_OK; i++)
        {
            const char *name;
            uint32_t in = offset;
            const dtype_t *member = class_member(type, i, &name, &in);
            status = class_write_at(pool, at, member, in, &v->list[i], commit);
        }
        return status;
    }
    if (dwarf_type_kind(type) == DW_KIND_ARRAY)
    {
        uint32_t count, step;
        const dtype_t *row = dwarf_type_row(type);
        dwarf_type_measure(row, &step);
        if (!dwarf_type_count(type, &count))
            return class_no_count(pool, type);
        if (v->kind != VALUE_LIST)
            return value_fail(pool, VALUE_TYPE, "expected a list of %u, not '%s'", (unsigned)count, value_type(v));
        if (v->count != count)
            return value_fail(pool, VALUE_RANGE, "expected a list of %u, got %zu", (unsigned)count, v->count);
        for (size_t i = 0; i < v->count && status == VALUE_OK; i++)
            status = class_write_at(pool, at, row, offset + (uint32_t)i * step, &v->list[i], commit);
        return status;
    }
    if (!class_is_number(type))
        return value_fail(pool, VALUE_TYPE, "cannot assign to '%s'", dwarf_type_plain(type));
    return class_write_number(pool, at, type, offset, v, commit);
}

value_status_t class_write(value_pool_t *pool, const class_bytes_t *at, const dtype_t *type, const value_t *v)
{
    value_status_t status = class_write_at(pool, at, type, 0, v, false);
    return status == VALUE_OK ? class_write_at(pool, at, type, 0, v, true) : status;
}

/* ---------------- a value of a class ---------------- */

static bool class_made_there(const class_bytes_t *at, uint32_t offset, uint32_t size)
{
    (void)at, (void)offset, (void)size;
    return true;
}

static void class_made_get(const class_bytes_t *at, uint32_t offset, uint32_t size, uint8_t *data)
{
    memcpy(data, at->data + offset, size);
}

static void class_made_put(const class_bytes_t *at, uint32_t offset, uint32_t size, const uint8_t *data)
{
    memcpy(at->data + offset, data, size);
}

/* The values of a list, with those of the lists in it. A tuple is one value for a struct,
 * and several for a number. out can be NULL. */
static size_t class_flat(const value_t *v, bool tuples, value_t *out)
{
    if (v->kind != VALUE_LIST && !(tuples && v->kind == VALUE_TUPLE))
    {
        if (out)
            *out = *v;
        return 1;
    }
    size_t n = 0;
    for (size_t i = 0; i < v->count; i++)
        n += class_flat(&v->list[i], tuples, out ? out + n : NULL);
    return n;
}

/* A value is made of its bytes, so a union has all its parts. */
value_status_t class_call(value_pool_t *pool, value_t *v, const value_t *args, size_t count)
{
    if (v->kind != VALUE_CLASS)
        return value_fail(pool, VALUE_TYPE, "'%s' object is not callable", value_type(v));
    const dtype_t *type = v->type;
    const bool array = dwarf_type_kind(type) == DW_KIND_ARRAY;
    const dtype_t *of = array ? dwarf_type_row(type) : type;
    const bool number = !class_struct(of) && dwarf_type_kind(of) != DW_KIND_ARRAY;
    if (count != 1 && (array || number))
        return value_fail(pool, VALUE_TYPE, "%s() takes one %s (%zu given)", class_text(pool, type), array ? "list" : "number or one list", count);
    value_t from = value_tuple(args, count, NULL);
    if (array || (count == 1 && (args[0].kind == VALUE_LIST || (number && args[0].kind == VALUE_TUPLE))))
    {
        const size_t several = class_flat(&args[0], number, NULL);
        value_t *flat = value_alloc(pool, several * sizeof *flat);
        class_flat(&args[0], number, flat);
        from = value_list(flat, several);
        type = array ? type : class_several(pool, of, several);
    }
    else if (number)
        from = args[0];
    uint32_t size;
    if (!dwarf_type_measure(type, &size) || size > 0x10000)
        return value_fail(pool, VALUE_RANGE, "%s has too many bytes", class_text(pool, type));
    uint8_t *data = value_alloc(pool, size);
    memset(data, 0, size);
    const class_bytes_t at = {.there = class_made_there, .get = class_made_get, .put = class_made_put, .data = data};
    const value_status_t status = class_write(pool, &at, type, &from);
    return status == VALUE_OK ? class_read(pool, &at, type, v) : status;
}
