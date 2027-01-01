/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include "host/sokol/cli/place.h"
#include "core/dap/program.h"
#include "host/sokol/cli/names.h"
#include "host/sokol/cli/script.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum { PLACE_MOST = 64 }; /* the places of one symbol */

/* What the symbols of the expression were, and which place is wanted of one that
 * overlays which take turns have. */
static struct
{
    int turn;      /* the place that such a symbol gives */
    int turns;     /* how many the first such symbol has, or 0 */
    uint32_t size; /* of the symbol that was looked up last */
    bool named;    /* there was a symbol */
} place;

/* A symbol as a script has it, but one that overlays which take turns have is
 * in each of them, loaded or not (program_places). */
static value_status_t place_lookup(value_pool_t *pool, expr_form_t form, const char *name, size_t len, value_t *out,
                                   expr_origin_t *origin)
{
    program_place_t places[PLACE_MOST];
    char why[8];
    const bool at_it = form == EXPR_NAME || form == EXPR_ADDR;
    const int n = at_it ? program_places(name, len, places, PLACE_MOST, why, sizeof why) : 0;
    place.named = true;
    place.size = n ? places[0].size : 0;
    if (n < 2)
        return names_lookup(pool, form, name, len, out, origin);
    if (!place.turns)
        place.turns = n;
    const program_place_t *at = &places[place.turn < n ? place.turn : 0];
    *out = value_number(at->addr);
    *origin = (expr_origin_t){name, len, at->xram, at->overlay};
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
    int64_t addr;
    place.turn = turn;
    place.size = 0;
    place.named = false;
    expr_start(&e, &place_host, pool, text, strlen(text));
    expr_fix(&e);
    value_status_t status = expr_read(&e, "", &v);
    if (status == VALUE_OK)
        status = value_as_number(pool, "address", &v, &addr);
    if (status == VALUE_OK && (addr < 0 || addr > 0xFFFF))
        status = value_fail(pool, VALUE_REFUSED, "address must be in range(0, 65536), not %" PRId64, addr);
    if (status != VALUE_OK)
        return false;
    /* A symbol alone is all of its bytes, and anything else that has one is a byte. */
    const uint32_t size = e.only == EXPR_ONLY_NAME ? place.size : e.origin.name ? 1 : 0;
    *out = (dbg_place_t){(uint16_t)addr, e.origin.xram, e.origin.name ? e.origin.overlay : OVERLAY_NONE, size,
                         place.named};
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
