/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_EXPR_H_
#define _HOST_SOKOL_CLI_EXPR_H_

#include "host/sokol/cli/value.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The expressions and assignments of the script language, with Python 3's syntax.
 * A line is read from left to right: a command takes its parts one after the
 * other. The machine and the program are behind expr_host_t. */

/* A name, or the text between the parentheses of address(), define(),
 * sizeof() or countof(). That text is not an expression, so it can hold a
 * path such as src/game.c/events. */
typedef enum
{
    EXPR_NAME,
    EXPR_ADDRESS,
    EXPR_DEFINE,
    EXPR_SIZEOF,
    EXPR_COUNTOF,
} expr_form_t;

/* Where an address is: the memory of the first symbol that it is made of, or XRAM
 * for the number of xram(). */
typedef struct
{
    const char *name; /* in the line, or NULL for an address of numbers alone */
    size_t len;
    bool xram;
    int overlay; /* of a name */
} expr_origin_t;

/* Numbers in memory, as uint16(page, 3). */
typedef struct
{
    int size; /* of each, in bytes */
    bool is_signed;
    int64_t addr;
    expr_origin_t origin;
    bool is_list; /* it has a count */
    int64_t count;
} expr_place_t;

/* A part of the machine that has a name, as pad[0].lx: its keys are 0 and "lx". */
#define EXPR_KEYS 3
typedef struct
{
    const char *name;
    size_t len;
    value_t keys[EXPR_KEYS];
    int count;
} expr_part_t;

typedef struct expr expr_t;

/* What a failure says is set with value_fail(). */
typedef struct
{
    /* The value of a name of the program. One that is an address sets the origin. */
    value_status_t (*lookup)(value_pool_t *pool, expr_form_t form, const char *name, size_t len, value_t *out,
                             expr_origin_t *origin);

    /* Whether a name is one of the machine's, and its value unless out is NULL. */
    bool (*word)(value_pool_t *pool, const char *name, size_t len, value_t *out);

    value_status_t (*read)(value_pool_t *pool, const expr_place_t *place, value_t *out);
    value_status_t (*write)(value_pool_t *pool, const expr_place_t *place, const value_t *value);

    value_status_t (*set)(value_pool_t *pool, const expr_part_t *part, const value_t *value);

    /* The CRC-32 of what only crc() can read, as crc(screenshot). */
    bool (*crc)(const char *name, size_t len, uint32_t *crc);

    /* `in` found a text in another one, where it ends at end. */
    void (*found)(const char *end);
} expr_host_t;

/* What an expression was when it was only a name of the program or the machine, or
 * only a text. */
typedef enum
{
    EXPR_MORE,
    EXPR_ONLY_NAME,
    EXPR_ONLY_TEXT,
} expr_only_t;

typedef enum
{
    EXPR_NO_TARGET,
    EXPR_MEMORY,
    EXPR_PART,
} expr_target_t;

struct expr
{
    const expr_host_t *host;
    value_pool_t *pool;
    const char *s, *end; /* what is left of the line */

    /* The next token: its text, and what it is worth. */
    int tok;
    const char *text;
    size_t len;
    int before; /* the token before it, and its text */
    const char *before_text;
    size_t before_len;
    expr_form_t form;
    value_t value;
    bool too_big, is_float;

    bool skip;   /* only the syntax is read */
    bool target; /* the place is wanted, not what is there */
    bool fixed;  /* an address that is worked out once: memory and the machine's names are refused */
    value_status_t refused; /* the first float */
    expr_origin_t origin;   /* of the value, outside of numbers in memory */

    expr_target_t target_kind;
    expr_place_t place;
    expr_part_t part;

    expr_only_t only;
    const char *name; /* of EXPR_ONLY_NAME */
    size_t name_len;

    /* The comparison that was worked out last: x, the operator and y. NULL when what
     * was last between and, or and not is none. */
    const char *compared;
    value_t x, y;
};

void expr_start(expr_t *e, const expr_host_t *host, value_pool_t *pool, const char *text, size_t len);

/* From here on nothing of the machine is read: numbers in memory, a name of the
 * machine and crc() of one are refused, so that the value can be kept. */
void expr_fix(expr_t *e);

/* The next expression. until is what can follow it: a word, or the end for "", or
 * anything for NULL. */
value_status_t expr_read(expr_t *e, const char *until, value_t *out);

/* The numbers in memory that are next, as uint8(lives). Anything can follow. */
value_status_t expr_place(expr_t *e, expr_place_t *out);

/* All that is left: an expression with its value, or an assignment, which has none. */
value_status_t expr_statement(expr_t *e, bool *assigned, value_t *out);

/* Takes the next word, up to a space, if it is this one. */
bool expr_keyword(expr_t *e, const char *word);

/* The next word, up to a space, or a text, whose value is then not None. False at
 * the end. */
value_status_t expr_item(expr_t *e, const char **word, size_t *len, value_t *text);

bool expr_more(expr_t *e);

/* Fails unless the line ends here, and fails in any case. */
value_status_t expr_end(expr_t *e);
value_status_t expr_wrong(expr_t *e);

/* Whether all that is left is a name of the program or the machine. */
bool expr_name_alone(expr_t *e, const char **name, size_t *len);

/* The length of a line without its comment, which begins with a # at the start of a
 * word, outside of quotes. */
size_t expr_length(const char *text, size_t len);

#endif /* _HOST_SOKOL_CLI_EXPR_H_ */
