/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_VALUE_H_
#define _HOST_SOKOL_CLI_VALUE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#include "core/dap/dwarf_info.h"

/* The values of the script language, with the rules that Python 3 has for them:
 * whole numbers, True and False, None, texts, lists, tuples, and hashes, which only
 * the machine makes. A number is from -2**63 to 2**64-1, and one that is not is an
 * error. A class is a type of the program or a number, as uint8. A symbol is an
 * address, which knows what is there: to everything but + and - it is the number. */
typedef enum
{
    VALUE_NONE,
    VALUE_BOOL,
    VALUE_NUMBER,
    VALUE_TEXT,
    VALUE_LIST,
    VALUE_TUPLE,
    VALUE_HASH,
    VALUE_CLASS,
    VALUE_SYMBOL,
} value_kind_t;

typedef struct value value_t;
typedef struct value_entry value_entry_t;

/* Where a symbol is. */
typedef struct
{
    const char *name; /* as it is written, balls[1].x, or NULL for one that was worked out */
    size_t len;
    bool there; /* false for what has no address, which has no number either */
    bool xram;
    int overlay;
    bool code;     /* an instruction is there */
    bool made;     /* it is a segment, a region or an overlay */
    bool has_size; /* without a class it can have one */
    uint32_t size;
    dwarf_place_t place; /* of a variable, which begins at offset in it */
    uint32_t offset;
} value_place_t;

struct value
{
    value_kind_t kind;
    bool negative; /* of a number */
    bool sparse;   /* a hash that shows only what is true */
    size_t count;  /* the bytes of a text, the values of a list, the entries of a hash */
    /* The class: of what is at a symbol, of a tuple that is a struct, of a number that
     * comes from memory or from uint8(), and of the part of a class that a number is the
     * offset of. NULL for none. */
    const dtype_t *type;
    union
    {
        const char *name;           /* of a hash, for messages */
        const value_place_t *where; /* of a symbol */
    };
    union
    {
        uint64_t bits; /* a number in two's complement; 0 or 1 for a bool */
        const char *text; /* UTF-8, with no 0 at its end */
        const value_t *list;
        const value_entry_t *hash;
    };
};

/* code is a number that finds the entry too, or -1. */
struct value_entry
{
    const char *key;
    int code;
    value_t value;
};

/* Python's exceptions for what can go wrong. */
typedef enum
{
    VALUE_OK,
    VALUE_SYNTAX,
    VALUE_NAME,
    VALUE_TYPE,
    VALUE_INDEX,
    VALUE_KEY,
    VALUE_RANGE, /* Python's ValueError */
    VALUE_ZERO,
    VALUE_OVERFLOW,
    VALUE_FLOAT, /* Python's answer is a float */
    VALUE_REFUSED,
} value_status_t;

/* Where values are made, and why the last failure was one. Nothing is freed until
 * all of it is. */
typedef struct
{
    struct value_block *blocks;
    char why[1024];
} value_pool_t;

void *value_alloc(value_pool_t *pool, size_t size);
void value_clear(value_pool_t *pool);
value_status_t value_fail(value_pool_t *pool, value_status_t status, const char *fmt, ...);

value_t value_none(void);
value_t value_bool(bool on);
value_t value_number(int64_t number);
value_t value_unsigned(uint64_t number);
value_t value_text(const char *text, size_t len); /* the text stays with the caller */
value_t value_string(const char *text);
value_t value_list(const value_t *values, size_t count);
value_t value_tuple(const value_t *values, size_t count, const dtype_t *type);
value_t value_class(const dtype_t *type);
value_t value_symbol(uint16_t addr, const dtype_t *type, const value_place_t *where);
value_t value_hash(const char *name, const value_entry_t *entries, size_t count, bool sparse);

/* The number of size bytes whose low byte is at data. */
value_t value_from_memory(const uint8_t *data, int size, bool is_signed);

/* An address as a symbol: a number is one of RAM. Without an address it fails. */
value_status_t value_place(value_pool_t *pool, const value_t *v, value_t *out);

/* What a symbol without an address is not in. */
const char *value_missing(const value_t *v);

/* Fails for a symbol that has no address. */
value_status_t value_there(value_pool_t *pool, const value_t *v);

/* Its type by the name that Python has for it. */
const char *value_type(const value_t *v);

bool value_true(const value_t *v);
bool value_equal(const value_t *a, const value_t *b);

/* The value as a C number. The first fails for anything else, and the second for
 * a number outside low to high too. */
value_status_t value_as_number(value_pool_t *pool, const char *what, const value_t *v, int64_t *out);
value_status_t value_in_range(value_pool_t *pool, const char *what, const value_t *v, int64_t low, int64_t high,
                              int64_t *out);

typedef enum
{
    VALUE_ADD,
    VALUE_SUB,
    VALUE_MUL,
    VALUE_FLOORDIV,
    VALUE_MOD,
    VALUE_POW,
    VALUE_SHL,
    VALUE_SHR,
    VALUE_AND,
    VALUE_OR,
    VALUE_XOR,
    VALUE_LT,
    VALUE_LE,
    VALUE_GT,
    VALUE_GE,
    VALUE_EQ,
    VALUE_NE,
} value_op_t;
const char *value_op_text(value_op_t op);

/* *a = *a op b. */
value_status_t value_binary(value_pool_t *pool, value_op_t op, value_t *a, const value_t *b);
value_status_t value_negate(value_pool_t *pool, value_t *v);
value_status_t value_invert(value_pool_t *pool, value_t *v);
value_status_t value_plus(value_pool_t *pool, value_t *v);

/* a in b. For a text in a text, end is where the match ends in b, or NULL. */
value_status_t value_in(value_pool_t *pool, const value_t *a, const value_t *b, bool *in, const char **end);

/* v[index], where an entry of a hash has a text or its code, and v[from:to:step],
 * where each can be None. */
value_status_t value_index(value_pool_t *pool, value_t *v, const value_t *index);
value_status_t value_slice(value_pool_t *pool, value_t *v, const value_t parts[3]);

/* How many characters a text has, or values a list or a tuple, or elements an array. */
value_status_t value_len(value_pool_t *pool, value_t *v);

/* A whole number as Python's hex() writes it. */
value_status_t value_hex(value_pool_t *pool, value_t *v);

/* CRC-32 as zlib has it: of the UTF-8 of a text, and of numbers as they are in
 * memory, where one without a class is a byte. */
value_status_t value_crc(value_pool_t *pool, const value_t *v, uint32_t *crc);

/* The value as one line of Python, made in the pool: a literal, where a class is its name. */
const char *value_python(value_pool_t *pool, const value_t *v);

/* The same, cut short after about 100 bytes. */
const char *value_shown(value_pool_t *pool, const value_t *v);

/* The bytes of the UTF-8 character at s, or 0 when none is there. */
size_t value_character(const char *s, const char *end);

/* Writes the UTF-8 of a code point and returns its length, or 0 for no
 * character. */
size_t value_utf8(uint32_t code, char out[4]);

#ifdef __cplusplus
}
#endif

#endif /* _HOST_SOKOL_CLI_VALUE_H_ */
