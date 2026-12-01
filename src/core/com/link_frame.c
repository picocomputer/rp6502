/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/com/link_frame.h"

void link_enc_init(link_enc_t *e)
{
    e->chan = LINK_CHANNELS;
    e->since = 0;
}

size_t link_enc_put(link_enc_t *e, uint8_t chan, uint8_t b,
                    uint8_t out[LINK_FRAME_MAX])
{
    size_t n = 0;
    if (chan != e->chan || e->since >= LINK_RENAME)
    {
        out[n++] = (uint8_t)(LINK_CHAN + chan);
        e->chan = chan;
        e->since = 0;
    }
    e->since++;
    if (b == LINK_FILL_LO || b >= LINK_CHAN)
    {
        out[n++] = LINK_ESC;
        b ^= LINK_ESC_XOR;
    }
    out[n++] = b;
    return n;
}

void link_dec_init(link_dec_t *d)
{
    d->chan = LINK_CHANNELS;
    d->esc = false;
}

bool link_dec_take(link_dec_t *d, uint8_t wire, uint8_t *chan, uint8_t *b)
{
    if (wire == LINK_FILL_LO || wire == LINK_FILL_HI)
        return false;
    /* No escaped byte is from 0xF0 up, so one there after an escape means
     * the escaped byte was lost, and it is taken as itself. */
    if (wire >= LINK_CHAN)
    {
        d->esc = wire == LINK_ESC;
        if (wire < LINK_CHAN + LINK_CHANNELS)
            d->chan = (uint8_t)(wire - LINK_CHAN);
        return false;
    }
    const bool esc = d->esc;
    d->esc = false;
    if (d->chan >= LINK_CHANNELS)
        return false;
    *chan = d->chan;
    *b = esc ? (uint8_t)(wire ^ LINK_ESC_XOR) : wire;
    return true;
}
