/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/value.h"
#include "host/sokol/cli/class.h"
#include "host/host.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- the pool ---------------- */

#define VALUE_BLOCK_SIZE 16384

struct value_block
{
    struct value_block *next;
    size_t used, size;
    uint64_t data[];
};

void *value_alloc(value_pool_t *pool, size_t size)
{
    size = (size + sizeof(uint64_t) - 1) / sizeof(uint64_t) * sizeof(uint64_t);
    struct value_block *block = pool->blocks;
    if (!block || block->size - block->used < size)
    {
        const size_t room = size > VALUE_BLOCK_SIZE ? size : VALUE_BLOCK_SIZE;
        block = malloc(sizeof *block + room);
        if (!block)
            abort();
        *block = (struct value_block){.next = pool->blocks, .size = room};
        pool->blocks = block;
    }
    void *at = (char *)block->data + block->used;
    block->used += size;
    return at;
}

/* The first block stays for the next line. */
void value_clear(value_pool_t *pool)
{
    struct value_block *block = pool->blocks;
    while (block && block->next)
    {
        struct value_block *next = block->next;
        free(block);
        block = next;
    }
    if (block)
        block->used = 0;
    pool->blocks = block;
    pool->why[0] = 0;
}

value_status_t value_fail(value_pool_t *pool, value_status_t status, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(pool->why, sizeof pool->why, fmt, ap);
    va_end(ap);
    return status;
}

/* ---------------- making values ---------------- */

value_t value_none(void) { return (value_t){.kind = VALUE_NONE}; }
value_t value_bool(bool on) { return (value_t){.kind = VALUE_BOOL, .bits = on}; }

value_t value_number(int64_t number)
{
    return (value_t){.kind = VALUE_NUMBER, .negative = number < 0, .bits = (uint64_t)number};
}

value_t value_unsigned(uint64_t number)
{
    return (value_t){.kind = VALUE_NUMBER, .bits = number};
}

value_t value_text(const char *text, size_t len)
{
    return (value_t){.kind = VALUE_TEXT, .text = text, .count = len};
}

value_t value_string(const char *text) { return value_text(text, strlen(text)); }

value_t value_list(const value_t *values, size_t count)
{
    return (value_t){.kind = VALUE_LIST, .list = values, .count = count};
}

value_t value_tuple(const value_t *values, size_t count, const dtype_t *type)
{
    return (value_t){.kind = VALUE_TUPLE, .list = values, .count = count, .type = type};
}

value_t value_class(const dtype_t *type) { return (value_t){.kind = VALUE_CLASS, .type = type}; }

value_t value_symbol(uint16_t addr, const dtype_t *type, const value_place_t *where)
{
    return (value_t){.kind = VALUE_SYMBOL, .type = type, .where = where, .bits = addr};
}

value_t value_hash(const char *name, const value_entry_t *entries, size_t count, bool sparse)
{
    return (value_t){.kind = VALUE_HASH, .name = name, .hash = entries, .count = count, .sparse = sparse};
}

value_t value_from_memory(const uint8_t *data, int size, bool is_signed)
{
    uint64_t bits = 0;
    for (int i = size; i--;)
        bits = bits << 8 | data[i];
    const bool negative = is_signed && data[size - 1] & 0x80;
    if (negative && size < 8)
        bits |= UINT64_MAX << (8 * size);
    return (value_t){.kind = VALUE_NUMBER, .negative = negative, .bits = bits};
}

/* ---------------- numbers ---------------- */

const char *value_type(const value_t *v)
{
    static const char *const types[] = {"NoneType", "bool", "int", "str", "list", "tuple", "dict", "type", "int"};
    return types[v->kind];
}

static bool value_numeric(const value_t *v)
{
    return v->kind == VALUE_NUMBER || v->kind == VALUE_BOOL || v->kind == VALUE_SYMBOL;
}

static bool value_several(const value_t *v) { return v->kind == VALUE_LIST || v->kind == VALUE_TUPLE; }

const char *value_missing(const value_t *v)
{
    return v->where->place.count ? "memory as it is declared" : "the linked program";
}

value_status_t value_there(value_pool_t *pool, const value_t *v)
{
    if (v->kind != VALUE_SYMBOL || v->where->there)
        return VALUE_OK;
    return value_fail(pool, VALUE_NAME, "'%.*s' is not in %s", (int)v->where->len, v->where->name,
                      value_missing(v));
}

value_status_t value_place(value_pool_t *pool, const value_t *v, value_t *out)
{
    static const value_place_t ram = {.there = true, .overlay = OVERLAY_NONE};
    int64_t addr;
    value_status_t status = value_as_number(pool, "address", v, &addr);
    if (status == VALUE_OK && (addr < 0 || addr > 0xFFFF))
        status = value_fail(pool, VALUE_REFUSED, "address must be in range(0, 65536), not %" PRId64, addr);
    if (status == VALUE_OK)
        *out = v->kind == VALUE_SYMBOL ? *v : value_symbol((uint16_t)addr, NULL, &ram);
    return status;
}

static uint64_t value_size(const value_t *v) { return v->negative ? 0 - v->bits : v->bits; }

static value_status_t value_overflow(value_pool_t *pool)
{
    return value_fail(pool, VALUE_OVERFLOW, "int too big to convert");
}

/* Sets a number from its sign and its size. */
static value_status_t value_make(value_pool_t *pool, value_t *v, bool negative, uint64_t size)
{
    if (negative && size > (uint64_t)1 << 63)
        return value_overflow(pool);
    *v = value_unsigned(negative ? 0 - size : size);
    v->negative = negative && size;
    return VALUE_OK;
}

/* Sets a number from its low 64 bits and its sign, which stands for all the bits
 * above them. */
static value_status_t value_make_bits(value_pool_t *pool, value_t *v, bool negative, uint64_t bits)
{
    if (negative && !(bits >> 63))
        return value_overflow(pool);
    *v = value_unsigned(bits);
    v->negative = negative;
    return VALUE_OK;
}

static value_status_t value_add(value_pool_t *pool, value_t *v, bool negative, uint64_t y)
{
    const uint64_t x = value_size(v);
    if (v->negative != negative)
        return x >= y ? value_make(pool, v, v->negative, x - y) : value_make(pool, v, negative, y - x);
    return x > UINT64_MAX - y ? value_overflow(pool) : value_make(pool, v, negative, x + y);
}

static bool value_product(uint64_t x, uint64_t y, uint64_t *out)
{
    if (x && y > UINT64_MAX / x)
        return false;
    *out = x * y;
    return true;
}

static value_status_t value_power(value_pool_t *pool, value_t *v, const value_t *b)
{
    if (b->negative)
        return v->bits ? value_fail(pool, VALUE_FLOAT, "expected an integer, not 'float'")
                       : value_fail(pool, VALUE_ZERO, "0.0 cannot be raised to a negative power");
    uint64_t x = value_size(v), result = 1;
    for (uint64_t y = b->bits; y; y >>= 1)
    {
        if ((y & 1) && !value_product(result, x, &result))
            return value_overflow(pool);
        if (y > 1 && !value_product(x, x, &x))
            return value_overflow(pool);
    }
    return value_make(pool, v, v->negative && b->bits & 1, result);
}

static value_status_t value_shift(value_pool_t *pool, value_op_t op, value_t *v, const value_t *b)
{
    if (b->negative)
        return value_fail(pool, VALUE_RANGE, "negative shift count");
    const uint64_t x = value_size(v), count = b->bits;
    if (op == VALUE_SHR)
    {
        /* Python rounds down, so -1 is the end for a number below 0. */
        const uint64_t down = v->negative ? x - 1 : x;
        const uint64_t left = count < 64 ? down >> count : 0;
        return value_make(pool, v, v->negative, v->negative ? left + 1 : left);
    }
    if (x && (count >= 64 || x << count >> count != x))
        return value_overflow(pool);
    return value_make(pool, v, v->negative, x ? x << count : 0);
}

static const char *const value_ops[] = {"+", "-", "*", "//", "%", "**", "<<", ">>", "&",
                                        "|", "^", "<", "<=", ">", ">=", "==", "!="};
const char *value_op_text(value_op_t op) { return value_ops[op]; }

/* -1, 0 or 1 for a below, equal to or above b. */
static int value_order(const value_t *a, const value_t *b)
{
    if (a->negative != b->negative)
        return a->negative ? -1 : 1;
    return (a->bits > b->bits) - (a->bits < b->bits);
}

/* What a symbol is moved by, or how far two are apart. */
static value_status_t value_move(value_pool_t *pool, value_op_t op, value_t *a, const value_t *b)
{
    const value_t *symbol = a->kind == VALUE_SYMBOL ? a : b;
    const value_place_t from = *symbol->where;
    const bool both = a->kind == VALUE_SYMBOL && b->kind == VALUE_SYMBOL;
    if (both && op == VALUE_ADD)
        return value_fail(pool, VALUE_TYPE, "cannot add two addresses");
    if (both && from.xram != b->where->xram)
        return value_fail(pool, VALUE_TYPE, "cannot subtract addresses in different memories");
    const value_status_t status = value_add(pool, a, b->negative != (op == VALUE_SUB), value_size(b));
    if (status != VALUE_OK || both || (op == VALUE_SUB && symbol == b))
        return status;
    value_place_t *to = value_alloc(pool, sizeof *to);
    *to = (value_place_t){.there = true, .xram = from.xram, .overlay = from.overlay};
    a->kind = VALUE_SYMBOL;
    a->where = to;
    return VALUE_OK;
}

value_status_t value_binary(value_pool_t *pool, value_op_t op, value_t *a, const value_t *b)
{
    value_status_t status = value_there(pool, a);
    if (status == VALUE_OK)
        status = value_there(pool, b);
    if (status != VALUE_OK)
        return status;
    if (op == VALUE_MUL && a->kind == VALUE_CLASS && value_numeric(b))
        return class_array(pool, a, b);
    if (op == VALUE_MUL && b->kind == VALUE_CLASS && value_numeric(a))
    {
        const value_t count = *a;
        *a = *b;
        return class_array(pool, a, &count);
    }
    if (op == VALUE_EQ || op == VALUE_NE)
    {
        *a = value_bool(value_equal(a, b) == (op == VALUE_EQ));
        return VALUE_OK;
    }
    if (!value_numeric(a) || !value_numeric(b))
        return value_fail(pool, VALUE_TYPE, op >= VALUE_LT ? "'%s' not supported between instances of '%s' and '%s'"
                                                           : "unsupported operand type(s) for %s: '%s' and '%s'",
                          value_ops[op], value_type(a), value_type(b));
    if (op <= VALUE_SUB && (a->kind == VALUE_SYMBOL || b->kind == VALUE_SYMBOL))
        return value_move(pool, op, a, b);
    const bool bools = a->kind == VALUE_BOOL && b->kind == VALUE_BOOL;
    const uint64_t x = value_size(a), y = value_size(b);
    switch (op)
    {
    case VALUE_ADD:
        return value_add(pool, a, b->negative, y);
    case VALUE_SUB:
        return value_add(pool, a, !b->negative, y);
    case VALUE_MUL:
    {
        uint64_t size;
        return value_product(x, y, &size) ? value_make(pool, a, a->negative != b->negative, size)
                                          : value_overflow(pool);
    }
    case VALUE_FLOORDIV:
    case VALUE_MOD:
    {
        if (!y)
            return value_fail(pool, VALUE_ZERO, "division by zero");
        /* Python rounds down where C rounds toward zero. */
        const uint64_t left = x % y;
        const bool differ = a->negative != b->negative, up = differ && left;
        if (op == VALUE_FLOORDIV)
            return value_make(pool, a, differ, x / y + up);
        return value_make(pool, a, b->negative, up ? y - left : left);
    }
    case VALUE_POW:
        return value_power(pool, a, b);
    case VALUE_SHL:
    case VALUE_SHR:
        return value_shift(pool, op, a, b);
    case VALUE_AND:
        status = value_make_bits(pool, a, a->negative && b->negative, a->bits & b->bits);
        break;
    case VALUE_OR:
        status = value_make_bits(pool, a, a->negative || b->negative, a->bits | b->bits);
        break;
    case VALUE_XOR:
        status = value_make_bits(pool, a, a->negative != b->negative, a->bits ^ b->bits);
        break;
    default:
    {
        const int order = value_order(a, b);
        *a = value_bool(op == VALUE_LT ? order < 0 : op == VALUE_LE ? order <= 0
                        : op == VALUE_GT ? order > 0 : order >= 0);
        return VALUE_OK;
    }
    }
    if (bools)
        a->kind = VALUE_BOOL;
    return status;
}

static value_status_t value_unary(value_pool_t *pool, const char *op, const value_t *v)
{
    return value_numeric(v) ? value_there(pool, v)
                            : value_fail(pool, VALUE_TYPE, "bad operand type for unary %s: '%s'", op, value_type(v));
}

value_status_t value_negate(value_pool_t *pool, value_t *v)
{
    const value_status_t status = value_unary(pool, "-", v);
    return status == VALUE_OK ? value_make(pool, v, !v->negative, value_size(v)) : status;
}

value_status_t value_invert(value_pool_t *pool, value_t *v)
{
    const value_status_t status = value_unary(pool, "~", v);
    return status == VALUE_OK ? value_make_bits(pool, v, !v->negative, ~v->bits) : status;
}

value_status_t value_plus(value_pool_t *pool, value_t *v)
{
    const value_status_t status = value_unary(pool, "+", v);
    return status == VALUE_OK ? value_make(pool, v, v->negative, value_size(v)) : status;
}

value_status_t value_in_range(value_pool_t *pool, const char *what, const value_t *v, int64_t low, int64_t high,
                              int64_t *out)
{
    if (!value_numeric(v))
        return value_fail(pool, VALUE_TYPE, "expected an integer, not '%s'", value_type(v));
    const value_status_t status = value_there(pool, v);
    if (status != VALUE_OK)
        return status;
    *out = (int64_t)v->bits;
    if ((!v->negative && v->bits > (uint64_t)INT64_MAX) || *out < low || *out > high)
        return value_fail(pool, VALUE_RANGE, "%s must be in range(%" PRId64 ", %" PRIu64 "), not %s", what,
                          low, (uint64_t)high + 1, value_shown(pool, v));
    return VALUE_OK;
}

value_status_t value_as_number(value_pool_t *pool, const char *what, const value_t *v, int64_t *out)
{
    return value_in_range(pool, what, v, INT64_MIN, INT64_MAX, out);
}

/* ---------------- truth and equality ---------------- */

bool value_true(const value_t *v)
{
    if (value_numeric(v))
        return v->bits != 0;
    if (v->kind == VALUE_CLASS)
        return true;
    if (v->kind != VALUE_HASH || !v->sparse)
        return v->count != 0;
    for (size_t i = 0; i < v->count; i++)
        if (value_true(&v->hash[i].value))
            return true;
    return false;
}

bool value_equal(const value_t *a, const value_t *b)
{
    if (value_numeric(a) && value_numeric(b))
        return !value_order(a, b);
    if (a->kind != b->kind || a->count != b->count)
        return false;
    if (a->kind == VALUE_TEXT)
        return !memcmp(a->text, b->text, a->count);
    if (a->kind == VALUE_CLASS)
        return class_same(a->type, b->type);
    for (size_t i = 0; i < a->count; i++)
    {
        if (value_several(a) ? !value_equal(&a->list[i], &b->list[i])
                                  : strcmp(a->hash[i].key, b->hash[i].key) ||
                                        !value_equal(&a->hash[i].value, &b->hash[i].value))
            return false;
    }
    return true;
}

/* ---------------- texts, lists and hashes ---------------- */

size_t value_utf8(uint32_t code, char out[4])
{
    if (code < 0x80)
    {
        out[0] = (char)code;
        return 1;
    }
    if (code > 0x10FFFF || (code >= 0xD800 && code < 0xE000))
        return 0;
    const size_t len = code < 0x800 ? 2 : code < 0x10000 ? 3 : 4;
    for (size_t i = len; --i; code >>= 6)
        out[i] = (char)(0x80 | (code & 0x3F));
    out[0] = (char)((0xF00 >> len) | code);
    return len;
}

size_t value_character(const char *s, const char *end)
{
    const unsigned char first = s < end ? (unsigned char)*s : 0xFF;
    const size_t len = first < 0x80 ? 1 : first < 0xC2 ? 0 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : first < 0xF5 ? 4 : 0;
    if (len > (size_t)(end - s))
        return 0;
    for (size_t i = 1; i < len; i++)
        if ((s[i] & 0xC0) != 0x80)
            return 0;
    return len;
}

/* The start of the character after n more. */
static const char *value_skip(const char *s, const char *end, uint64_t n)
{
    while (n && s < end)
    {
        s++;
        while (s < end && (*s & 0xC0) == 0x80)
            s++;
        n--;
    }
    return s;
}

static uint64_t value_length(const value_t *v)
{
    if (v->kind != VALUE_TEXT)
        return v->count;
    uint64_t length = 0;
    for (size_t i = 0; i < v->count; i++)
        length += (v->text[i] & 0xC0) != 0x80;
    return length;
}

static const char *value_find(const char *s, size_t size, const char *text, size_t len)
{
    const char *end = s + size;
    if (!len)
        return s;
    for (; (size_t)(end - s) >= len; s++)
    {
        s = memchr(s, text[0], (size_t)(end - s) - len + 1);
        if (!s)
            return NULL;
        if (!memcmp(s, text, len))
            return s;
    }
    return NULL;
}

value_status_t value_in(value_pool_t *pool, const value_t *a, const value_t *b, bool *in, const char **end)
{
    *in = false;
    *end = NULL;
    if (value_several(b))
    {
        for (size_t i = 0; i < b->count && !*in; i++)
            *in = value_equal(a, &b->list[i]);
        return VALUE_OK;
    }
    if (b->kind != VALUE_TEXT)
        return value_fail(pool, VALUE_TYPE, "argument of type '%s' is not iterable", value_type(b));
    if (a->kind != VALUE_TEXT)
        return value_fail(pool, VALUE_TYPE, "'in <string>' requires string as left operand, not %s", value_type(a));
    const char *at = value_find(b->text, b->count, a->text, a->count);
    *in = at != NULL;
    if (at)
        *end = at + a->count;
    return VALUE_OK;
}

static value_status_t value_entry(value_pool_t *pool, value_t *v, const value_t *key)
{
    for (size_t i = 0; i < v->count; i++)
    {
        const value_entry_t *e = &v->hash[i];
        if (key->kind == VALUE_TEXT ? strlen(e->key) == key->count && !memcmp(e->key, key->text, key->count)
                                    : value_numeric(key) && e->code >= 0 && !key->negative && key->bits == (uint64_t)e->code)
        {
            *v = e->value;
            return VALUE_OK;
        }
    }
    if (key->kind == VALUE_TEXT)
        return value_fail(pool, VALUE_KEY, "'%s' has no attribute '%.*s'", v->name, (int)key->count, key->text);
    return value_fail(pool, VALUE_KEY, "'%s' has no key %s", v->name, value_shown(pool, key));
}

value_status_t value_index(value_pool_t *pool, value_t *v, const value_t *index)
{
    if (v->kind == VALUE_HASH)
        return value_entry(pool, v, index);
    if (v->kind != VALUE_TEXT && !value_several(v))
        return value_fail(pool, VALUE_TYPE, "'%s' object is not subscriptable", value_type(v));
    const bool list = value_several(v);
    const char *what = list ? value_type(v) : "string";
    if (!value_numeric(index))
        return value_fail(pool, VALUE_TYPE, list ? "%s indices must be integers or slices, not %s"
                                                 : "%s indices must be integers, not '%s'", what, value_type(index));
    const uint64_t length = value_length(v), size = value_size(index);
    if (index->negative ? size > length : size >= length)
        return value_fail(pool, VALUE_INDEX, "%s index out of range", what);
    const uint64_t at = index->negative ? length - size : size;
    if (list)
    {
        *v = v->list[at];
        return VALUE_OK;
    }
    const char *end = v->text + v->count, *s = value_skip(v->text, end, at);
    *v = value_text(s, (size_t)(value_skip(s, end, 1) - s));
    return VALUE_OK;
}

/* A bound of a slice, where the ends are -1 and length for one that goes down, or
 * 0 and length. */
static value_status_t value_bound(value_pool_t *pool, const value_t *v, int64_t length, bool down,
                                  int64_t missing, int64_t *out)
{
    *out = missing;
    if (v->kind == VALUE_NONE)
        return VALUE_OK;
    if (!value_numeric(v))
        return value_fail(pool, VALUE_TYPE, "slice indices must be integers or None");
    const uint64_t size = value_size(v), room = (uint64_t)length;
    if (v->negative)
        *out = size > room ? (down ? -1 : 0) : length - (int64_t)size;
    else
        *out = size >= room ? (down ? length - 1 : length) : (int64_t)size;
    return VALUE_OK;
}

value_status_t value_slice(value_pool_t *pool, value_t *v, const value_t parts[3])
{
    if (v->kind != VALUE_TEXT && !value_several(v))
        return value_fail(pool, VALUE_TYPE, "'%s' object is not subscriptable", value_type(v));
    v->type = NULL; /* a part of a struct is none */
    const int64_t length = (int64_t)value_length(v);
    bool down = false;
    uint64_t step = 1;
    if (parts[2].kind != VALUE_NONE)
    {
        if (!value_numeric(&parts[2]))
            return value_fail(pool, VALUE_TYPE, "slice indices must be integers or None");
        down = parts[2].negative;
        step = value_size(&parts[2]);
        if (!step)
            return value_fail(pool, VALUE_RANGE, "slice step cannot be zero");
    }
    int64_t from, to;
    value_status_t status = value_bound(pool, &parts[0], length, down, down ? length - 1 : 0, &from);
    if (status == VALUE_OK)
        status = value_bound(pool, &parts[1], length, down, down ? -1 : length, &to);
    if (status != VALUE_OK)
        return status;
    const int64_t span = down ? from - to : to - from;
    const size_t count = span > 0 ? (size_t)(((uint64_t)span - 1) / step + 1) : 0;
    if (step == 1 && !down)
    {
        if (value_several(v))
            v->list += from, v->count = count;
        else
        {
            const char *end = v->text + v->count, *s = value_skip(v->text, end, (uint64_t)from);
            *v = value_text(s, (size_t)(value_skip(s, end, count) - s));
        }
        return VALUE_OK;
    }
    if (value_several(v))
    {
        value_t *list = value_alloc(pool, count * sizeof *list);
        for (size_t i = 0; i < count; i++)
            list[i] = v->list[down ? (uint64_t)from - i * step : (uint64_t)from + i * step];
        v->list = list;
        v->count = count;
        return VALUE_OK;
    }
    /* Where each character starts. */
    size_t *at = value_alloc(pool, ((size_t)length + 1) * sizeof *at);
    size_t n = 0;
    for (size_t i = 0; i < v->count; i++)
        if ((v->text[i] & 0xC0) != 0x80)
            at[n++] = i;
    at[n] = v->count;
    char *text = value_alloc(pool, v->count);
    size_t len = 0;
    for (size_t i = 0; i < count; i++)
    {
        const size_t c = (size_t)(down ? (uint64_t)from - i * step : (uint64_t)from + i * step);
        memcpy(text + len, v->text + at[c], at[c + 1] - at[c]);
        len += at[c + 1] - at[c];
    }
    *v = value_text(text, len);
    return VALUE_OK;
}

value_status_t value_len(value_pool_t *pool, value_t *v)
{
    uint32_t count;
    if ((v->kind == VALUE_SYMBOL || v->kind == VALUE_CLASS) && dwarf_type_count(v->type, &count))
    {
        *v = value_unsigned(count);
        return VALUE_OK;
    }
    if (v->kind != VALUE_TEXT && !value_several(v))
        return value_fail(pool, VALUE_TYPE, "object of type '%s' has no len()", value_type(v));
    *v = value_unsigned(value_length(v));
    return VALUE_OK;
}

value_status_t value_hex(value_pool_t *pool, value_t *v)
{
    enum { MOST = sizeof "-0x8000000000000000" };
    if (!value_numeric(v))
        return value_fail(pool, VALUE_TYPE, "expected an integer, not '%s'", value_type(v));
    char *text = value_alloc(pool, MOST);
    snprintf(text, MOST, "%s0x%" PRIx64, v->negative ? "-" : "", value_size(v));
    *v = value_string(text);
    return VALUE_OK;
}

/* ---------------- CRC-32 ---------------- */

static value_status_t value_crc_add(value_pool_t *pool, const value_t *v, uint32_t *crc)
{
    value_status_t status = VALUE_OK;
    if (value_several(v))
    {
        for (size_t i = 0; i < v->count && status == VALUE_OK; i++)
            status = value_crc_add(pool, &v->list[i], crc);
        return status;
    }
    const int size = v->kind == VALUE_NUMBER && v->type ? (int)dwarf_type_extent(v->type) : 1;
    if (v->kind != VALUE_NUMBER || !v->type)
    {
        int64_t number;
        status = value_in_range(pool, "byte", v, 0, 255, &number);
        if (status != VALUE_OK)
            return status;
    }
    uint8_t data[8];
    for (int i = 0; i < size; i++)
        data[i] = (uint8_t)(v->bits >> (8 * i));
    *crc = host_crc32(*crc, data, (size_t)size);
    return VALUE_OK;
}

value_status_t value_crc(value_pool_t *pool, const value_t *v, uint32_t *crc)
{
    *crc = 0;
    if (v->kind == VALUE_TEXT)
    {
        *crc = host_crc32(0, v->text, v->count);
        return VALUE_OK;
    }
    return value_crc_add(pool, v, crc);
}

/* ---------------- writing ---------------- */

/* With no buffer it only counts. */
typedef struct
{
    value_pool_t *pool;
    char *out;
    size_t len;
    size_t most; /* it can stop once it has this many */
} value_writer_t;

static void value_put(value_writer_t *w, const char *text, size_t len)
{
    if (w->out)
        memcpy(w->out + w->len, text, len);
    w->len += len;
}

static void value_puts(value_writer_t *w, const char *text) { value_put(w, text, strlen(text)); }

static void value_write_text(value_writer_t *w, const char *text, size_t len)
{
    static const char codes[] = "\"\\\b\f\n\r\t", names[] = "\"\\bfnrt";
    value_puts(w, "\"");
    for (size_t i = 0; i < len && w->len < w->most; i++)
    {
        const unsigned char c = (unsigned char)text[i];
        const char *code = c ? strchr(codes, c) : NULL;
        char escape[8];
        if (code)
            snprintf(escape, sizeof escape, "\\%c", names[code - codes]);
        else if (c < ' ' || c == 0x7F)
            snprintf(escape, sizeof escape, "\\x%02x", c);
        else
        {
            value_put(w, &text[i], 1);
            continue;
        }
        value_puts(w, escape);
    }
    value_puts(w, "\"");
}

static void value_write(value_writer_t *w, const value_t *v)
{
    char number[24];
    switch (v->kind)
    {
    case VALUE_NONE:
        value_puts(w, "None");
        break;
    case VALUE_BOOL:
        value_puts(w, v->bits ? "True" : "False");
        break;
    case VALUE_NUMBER:
    case VALUE_SYMBOL:
        snprintf(number, sizeof number, "%s%" PRIu64, v->negative ? "-" : "", value_size(v));
        value_puts(w, number);
        break;
    case VALUE_TEXT:
        value_write_text(w, v->text, v->count);
        break;
    case VALUE_LIST:
    case VALUE_TUPLE:
        value_puts(w, v->kind == VALUE_LIST ? "[" : "(");
        for (size_t i = 0; i < v->count && w->len < w->most; i++)
        {
            if (i)
                value_puts(w, ", ");
            value_write(w, &v->list[i]);
        }
        value_puts(w, v->kind == VALUE_LIST ? "]" : v->count == 1 ? ",)" : ")");
        break;
    case VALUE_CLASS:
        value_puts(w, "\"");
        value_puts(w, class_text(w->pool, v->type));
        value_puts(w, "\"");
        break;
    case VALUE_HASH:
        value_puts(w, "{");
        for (size_t i = 0, n = 0; i < v->count && w->len < w->most; i++)
        {
            const value_entry_t *e = &v->hash[i];
            if (v->sparse && !value_true(&e->value))
                continue;
            if (n++)
                value_puts(w, ", ");
            value_write_text(w, e->key, strlen(e->key));
            value_puts(w, ": ");
            value_write(w, &e->value);
        }
        value_puts(w, "}");
        break;
    }
}

static char *value_written(value_pool_t *pool, const value_t *v, size_t most)
{
    value_writer_t w = {.pool = pool, .most = most};
    value_write(&w, v);
    w.out = value_alloc(pool, w.len + 1);
    w.len = 0;
    value_write(&w, v);
    w.out[w.len] = 0;
    return w.out;
}

const char *value_python(value_pool_t *pool, const value_t *v)
{
    return value_written(pool, v, SIZE_MAX);
}

const char *value_shown(value_pool_t *pool, const value_t *v)
{
    enum { MOST = 100 };
    char *text = value_written(pool, v, MOST + 8);
    size_t len = strlen(text);
    if (len <= MOST)
        return text;
    len = MOST;
    while ((text[len] & 0xC0) == 0x80)
        len--;
    char *cut = value_alloc(pool, len + 4);
    memcpy(cut, text, len);
    strcpy(cut + len, "...");
    return cut;
}
