/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/place.h"
#include "core/dap/program.h"
#include "host/sokol/cli/class.h"
#include "host/sokol/cli/expr.h"
#include "host/sokol/cli/names.h"
#include "host/sokol/cli/script.h"
#include <stdio.h>
#include <string.h>

enum { PLACE_MOST = 64 }; /* the places of one symbol */

/* Which place is wanted of a symbol that overlays which take turns have. */
static struct
{
    int turn;   /* the place that such a symbol gives */
    int turns;  /* how many the first such symbol has, or 0 */
    bool named; /* there was a name of the program */
    bool symbol; /* which is an address */
} place;

/* A symbol as a script has it, but one that overlays which take turns have is
 * in each of them, loaded or not (program_places). */
static value_status_t place_lookup(value_pool_t *pool, const char *name, size_t len, bool size, value_t *out)
{
    program_value_t places[PLACE_MOST];
    char why[8];
    if (names_memory(pool, name, len, out))
        return VALUE_OK;
    const int n = program_places(name, len, places, PLACE_MOST, why, sizeof why);
    place.named = true;
    place.symbol = place.symbol || n;
    if (n < 2)
        return names_lookup(pool, name, len, size, out);
    if (!place.turns)
        place.turns = n;
    *out = names_value(pool, &places[place.turn < n ? place.turn : 0], name, len);
    return VALUE_OK;
}

/* crc() has only values to read here, and `in` nothing to tell. */
static bool place_crc(const char *name, size_t len, uint32_t *crc)
{
    (void)name, (void)len, (void)crc;
    return false;
}

static void place_found(const char *end) { (void)end; }

static const expr_host_t place_host = {
    .lookup = place_lookup,
    .has = program_has,
    .word = script_word,
    .crc = place_crc,
    .found = place_found,
};

/* The place that the text is for one turn. False with why in the pool. */
static bool place_one(value_pool_t *pool, const char *text, int turn, dbg_place_t *out)
{
    expr_t e;
    value_t v;
    uint32_t size;
    place.turn = turn;
    place.named = place.symbol = false;
    expr_start(&e, &place_host, pool, text, strlen(text));
    expr_fix(&e);
    value_status_t status = expr_read(&e, "", &v);
    if (status == VALUE_OK)
        status = value_place(pool, &v, &v);
    if (status != VALUE_OK)
        return false;
    /* A symbol alone is all of its bytes, and anything else that has one is a byte. */
    if (!v.where->name || !class_size(&v, &size) || !size)
        size = 1;
    *out = (dbg_place_t){(uint16_t)v.bits, v.where->xram, v.where->overlay, place.symbol ? size : 0, place.named};
    return true;
}

int place_typed(const char *text, dbg_place_t *out, int max, char *why, size_t why_size)
{
    static value_pool_t pool;
    int count = 0;
    place.turns = 0;
    while (count < max && count < (place.turns ? place.turns : 1) && place_one(&pool, text, count, &out[count]))
        count++;
    snprintf(why, why_size, "%s", count ? "" : pool.why);
    value_clear(&pool);
    return count;
}
