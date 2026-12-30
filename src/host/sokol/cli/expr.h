/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#ifndef _HOST_SOKOL_CLI_EXPR_H_
#define _HOST_SOKOL_CLI_EXPR_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* expr_eval evaluates script expressions with Python 3's rules for whole
 * numbers. Numbers are 64-bit, and a result that does not fit is an overflow
 * error. Floats are not allowed, so a float such as 1.5, a /, or a negative
 * power is an error. */

typedef enum
{
    EXPR_OK,
    EXPR_BAD,
    EXPR_UNKNOWN,
    EXPR_AMBIGUOUS,
    EXPR_ZERO,
    EXPR_OVERFLOW,
    EXPR_SHIFT,
    EXPR_FLOAT,
    EXPR_DIVIDE,
    EXPR_REFUSED,
    EXPR_CHARACTER,
} expr_status_t;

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

/* A number in memory, as uint16(page) or xram.int8(ball + 2). */
typedef enum
{
    EXPR_UINT8,
    EXPR_INT8,
    EXPR_UINT16,
    EXPR_INT16,
    EXPR_UINT32,
    EXPR_INT32,
} expr_type_t;
int expr_type_size(expr_type_t type);

/* Each function sets the value and returns EXPR_OK, or it returns another status,
 * which is then that of the expression.
 *
 * lookup reads a name. It returns EXPR_UNKNOWN, EXPR_AMBIGUOUS, or EXPR_REFUSED
 * for a name that has no such value.
 *
 * begin comes before the address of a number in memory is worked out, and read
 * after it. space is what is before the ., and empty without one. value is NULL
 * for expr_place, which wants to know only where the number is. */
typedef struct
{
    expr_status_t (*lookup)(expr_form_t form, const char *name, size_t len, int64_t *value);
    void (*begin)(void);
    expr_status_t (*read)(const char *space, size_t len, expr_type_t type, int64_t addr,
                          int64_t *value);
} expr_host_t;

/* Reads a character in single quotes, such as 'h' or '\n', which is its number:
 * an ASCII character or one of Python's escapes but \u, \U and \N. Returns the
 * end, or NULL if there is no such character at s. */
const char *expr_character(const char *s, const char *end, int64_t *value);

/* The last comparison that was worked out: x, the operator and y. */
typedef struct
{
    bool any;
    int64_t x, y;
    const char *op;
} expr_compared_t;

/* With rest, what follows the expression may be more text, and rest is where it
 * starts. compared can be NULL. */
expr_status_t expr_eval(const char *text, size_t len, const expr_host_t *host,
                        int64_t *out, const char **rest, expr_compared_t *compared);

/* The text is one number in memory and nothing else. read gets it, with a value of
 * NULL. */
expr_status_t expr_place(const char *text, size_t len, const expr_host_t *host);

#endif /* _HOST_SOKOL_CLI_EXPR_H_ */
