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

/* The expressions and assignments of the script language, with Python 3's syntax, and
 * the $FF, %1010, <address and >address of assembly.
 * A line is read from left to right: a command takes its parts one after the
 * other. The machine and the program are behind expr_host_t. */

/* A part of the machine that has a name, as gamepad[0].lx: its keys are 0 and "lx". */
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
    /* A name of the program, with the parts that a . leads to: a symbol, a class or a
     * number. With size it is asked only for its size. */
    value_status_t (*lookup)(value_pool_t *pool, const char *name, size_t len, bool size, value_t *out);

    /* Whether the program has a name. */
    bool (*has)(const char *name, size_t len);

    /* Whether a name is one of the machine's, and its value unless out is NULL. */
    bool (*word)(value_pool_t *pool, const char *name, size_t len, value_t *out);

    /* What is in memory at a symbol that has a class. */
    value_status_t (*read)(value_pool_t *pool, const value_t *symbol, value_t *out);
    value_status_t (*write)(value_pool_t *pool, const value_t *symbol, const value_t *value);

    value_status_t (*set)(value_pool_t *pool, const expr_part_t *part, const value_t *value);

    /* The CRC-32 of what only crc() can read, as crc(screenshot). */
    bool (*crc)(const char *name, size_t len, uint32_t *crc);

    /* `in` found a text in another one, where it ends at end. */
    void (*found)(const char *end);
} expr_host_t;

/* What an expression was when it was only a name of the machine, or only a text. */
typedef enum
{
    EXPR_MORE,
    EXPR_ONLY_WORD,
    EXPR_ONLY_TEXT,
} expr_only_t;

typedef enum
{
    EXPR_NO_TARGET,
    EXPR_MEMORY, /* val() */
    EXPR_PART,
} expr_target_t;

/* What the value of a symbol is for. */
typedef enum
{
    EXPR_FOR_NUMBER,
    EXPR_FOR_PLACE, /* it can have no address */
    EXPR_FOR_SIZE,
} expr_for_t;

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
    value_t value;
    bool too_big, is_float;

    int depth; /* how many brackets and operators are around the next token */
    int inside; /* how many brackets alone */

    bool skip;   /* only the syntax is read */
    bool target; /* the place is wanted, not what is there */
    bool fixed;  /* an address that is worked out once: memory and the machine's names are refused */
    bool ours;   /* an address: a name is the program's if it has it, and else the machine's */
    bool parts;  /* a space can end it, before what begins the next part of a command */
    expr_for_t use;
    value_status_t refused; /* the first float */

    expr_target_t target_kind;
    value_t place;
    expr_part_t part;

    expr_only_t only;

    /* The comparison that was worked out last: x, the operator and y. NULL when what
     * was last between and, or and not is none. */
    const char *compared;
    value_t x, y;
};

void expr_start(expr_t *e, const expr_host_t *host, value_pool_t *pool, const char *text, size_t len);

/* All of it is an address that is kept, so nothing of the machine is read: val(), a name
 * of the machine and crc() of one are refused. */
void expr_fix(expr_t *e);

/* What is wrong in the text of an expression, which is all that is left, whatever its
 * names are. Nothing is worked out. */
value_status_t expr_syntax(expr_t *e);

/* The next expression. until is what can follow it: a word, or the end for "", or
 * anything for NULL. What follows then begins after a space: a bracket, or an operator
 * that can be in front of a value and has no space after it, as in `score -1`. */
value_status_t expr_read(expr_t *e, const char *until, value_t *out);

/* The same for an address. A name in it is the program's if the program has it, and the
 * machine's only if not. So it is in the parentheses of val(), sizeof() and len(). */
value_status_t expr_address(expr_t *e, const char *until, value_t *out);

/* All that is left: an expression with its value, or an assignment, which has none. The
 * value can be a symbol without an address. */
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

/* The length of a line without its comment, which begins with a # at the start of a
 * word, outside of quotes. */
size_t expr_length(const char *text, size_t len);

#endif /* _HOST_SOKOL_CLI_EXPR_H_ */
