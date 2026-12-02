/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "core/com/dcon_link.h"
#include "core/com/dcon.h"
#include "core/com/link_frame.h"
#include "core/sys/sst.h"
#include "host/host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DCON_LINK_OUT ((uint32_t)RP6502_CONSOLE_DEBUG_OUT)
#define DCON_LINK_IN ((uint32_t)RP6502_CONSOLE_DEBUG_IN)

static const dcon_link_port_t *dcon_link_port;

/* The block, as the tool sees it: the proxy writes the tool's words. */
static volatile dcon_header_t *dcon_link_blk;
static volatile uint8_t *dcon_link_out;
static volatile uint8_t *dcon_link_in;

static link_enc_t dcon_link_enc;
static link_dec_t dcon_link_dec;

/* The wire bytes of the data byte the port has not taken yet. */
static uint8_t dcon_link_wire[LINK_FRAME_MAX];
static uint8_t dcon_link_wire_n, dcon_link_wire_at;

/* The status line going out, and what it said. */
static char dcon_link_st[96];
static uint32_t dcon_link_st_n, dcon_link_st_at;
static uint64_t dcon_link_st_us;
static bool dcon_link_st_ask;
static uint32_t dcon_link_st_boot, dcon_link_st_pace, dcon_link_st_released;
static uint32_t dcon_link_st_room;

static uint32_t dcon_link_in_got;

/* The tool holds the console's output where it is. */
static bool dcon_link_hold;

/* The control line coming in. */
static char dcon_link_line[DCON_LINK_LINE_MAX];
static uint32_t dcon_link_line_n;
static bool dcon_link_line_over;

/* The host's channel's bytes waiting for the port: q_n of them, the
 * oldest at q_tail. */
static uint8_t dcon_link_q[DCON_LINK_QUEUE];
static uint32_t dcon_link_q_tail, dcon_link_q_n;

/* The proxy is the tool's, on the bench: a load must not rewind what the
 * tool was sent, and the host attaches the port. */
#define DCON_LINK_SST(X)                                       \
    X(SKIP, dcon_link_port, "host wiring")                     \
    X(SKIP, dcon_link_blk, "host wiring")                      \
    X(SKIP, dcon_link_out, "host wiring")                      \
    X(SKIP, dcon_link_in, "host wiring")                       \
    X(SKIP, dcon_link_enc, "the tool's link")                  \
    X(SKIP, dcon_link_dec, "the tool's link")                  \
    X(SKIP, dcon_link_wire, "the tool's link")                 \
    X(SKIP, dcon_link_wire_n, "the tool's link")               \
    X(SKIP, dcon_link_wire_at, "the tool's link")              \
    X(SKIP, dcon_link_st, "the tool's link")                   \
    X(SKIP, dcon_link_st_n, "the tool's link")                 \
    X(SKIP, dcon_link_st_at, "the tool's link")                \
    X(SKIP, dcon_link_st_us, "the tool's link, on the host's clock") \
    X(SKIP, dcon_link_st_ask, "the tool's link")               \
    X(SKIP, dcon_link_st_boot, "the tool's link")              \
    X(SKIP, dcon_link_st_pace, "the tool's link")              \
    X(SKIP, dcon_link_st_released, "the tool's link")          \
    X(SKIP, dcon_link_st_room, "the tool's link")              \
    X(SKIP, dcon_link_in_got, "the tool's link")               \
    X(SKIP, dcon_link_hold, "the tool's link")                 \
    X(SKIP, dcon_link_line, "the tool's link")                 \
    X(SKIP, dcon_link_line_n, "the tool's link")               \
    X(SKIP, dcon_link_line_over, "the tool's link")            \
    X(SKIP, dcon_link_q, "the tool's link")                    \
    X(SKIP, dcon_link_q_tail, "the tool's link")               \
    X(SKIP, dcon_link_q_n, "the tool's link")
SST_TABLE(dcon_link, DCON_LINK_SST)

static uint32_t dcon_link_in_room(void)
{
    return (dcon_link_blk->in_rd + DCON_LINK_IN - 1 - dcon_link_blk->in_wr) %
           DCON_LINK_IN;
}

/* The words of a control line after its command, as numbers. */
static bool dcon_link_nums(const char *s, uint32_t *v, int n)
{
    for (int i = 0; i < n; i++)
    {
        char *end;
        v[i] = (uint32_t)strtoul(s, &end, 10);
        if (end == s)
            return false;
        s = end;
    }
    while (*s == ' ')
        s++;
    return !*s;
}

static void dcon_link_control(const char *line)
{
    volatile dcon_header_t *blk = dcon_link_blk;
    uint32_t v[2];
    if (!strncmp(line, "pace ", 5) && dcon_link_nums(line + 5, v, 2))
        blk->pace = v[1] << 1 | (v[0] & 1);
    else if (!strcmp(line, "brk"))
        blk->brk = blk->brk + 1;
    else if (!strncmp(line, "hold ", 5) && dcon_link_nums(line + 5, v, 1))
        dcon_link_hold = v[0] != 0;
    else if (!strcmp(line, "skip"))
        blk->out_rd = blk->out_wr;
    else if (!strcmp(line, "credit"))
        dcon_link_st_ask = true;
    else if (!strcmp(line, "reset"))
        dcon_link_port->reset();
}

static void dcon_link_control_byte(uint8_t b)
{
    if (b == '\r')
        return;
    if (b != '\n')
    {
        if (dcon_link_line_n + 1 < DCON_LINK_LINE_MAX)
            dcon_link_line[dcon_link_line_n++] = (char)b;
        else
            dcon_link_line_over = true;
        return;
    }
    dcon_link_line[dcon_link_line_n] = 0;
    if (!dcon_link_line_over)
        dcon_link_control(dcon_link_line);
    dcon_link_line_n = 0;
    dcon_link_line_over = false;
}

/* Everything the port brought, sent where its channel goes. */
static void dcon_link_rx(void)
{
    volatile dcon_header_t *blk = dcon_link_blk;
    int w;
    while ((w = dcon_link_port->take()) >= 0)
    {
        uint8_t ch, b;
        if (!link_dec_take(&dcon_link_dec, (uint8_t)w, &ch, &b))
            continue;
        if (ch == LINK_CH_CONSOLE)
        {
            dcon_link_in_got++;
            if (dcon_link_in_room())
            {
                const uint32_t wr = blk->in_wr;
                dcon_link_in[wr] = b;
                blk->in_wr = (wr + 1) % DCON_LINK_IN;
            }
        }
        else if (ch == LINK_CH_CONTROL)
            dcon_link_control_byte(b);
        else if (ch == dcon_link_port->ch)
            dcon_link_port->rx(b);
    }
}

/* A status line, when one is due and the last has gone. */
static void dcon_link_status(void)
{
    if (dcon_link_st_n)
        return;
    volatile dcon_header_t *blk = dcon_link_blk;
    const uint32_t boot = blk->boot, pace = blk->pace,
                   released = blk->released, room = dcon_link_in_room();
    const uint64_t since = host_clock_us() - dcon_link_st_us;
    const bool changed = boot != dcon_link_st_boot || pace != dcon_link_st_pace ||
                         released != dcon_link_st_released ||
                         room != dcon_link_st_room;
    if (!dcon_link_st_ask && !(changed && since >= DCON_LINK_ST_MIN_US) &&
        since < DCON_LINK_ST_MAX_US)
        return;
    const int n = snprintf(dcon_link_st, sizeof dcon_link_st,
                           "st %lu %lu %lu %lu %lu %lu %lu %lu\n",
                           (unsigned long)boot, (unsigned long)blk->dropped,
                           (unsigned long)pace, (unsigned long)released,
                           (unsigned long)room, (unsigned long)dcon_link_in_got,
                           (unsigned long)DCON_LINK_OUT,
                           (unsigned long)DCON_LINK_IN);
    if (n <= 0 || (size_t)n >= sizeof dcon_link_st)
        return;
    dcon_link_st_n = (uint32_t)n;
    dcon_link_st_at = 0;
    dcon_link_st_us = host_clock_us();
    dcon_link_st_ask = false;
    dcon_link_st_boot = boot;
    dcon_link_st_pace = pace;
    dcon_link_st_released = released;
    dcon_link_st_room = room;
}

/* Data bytes to the port while it has room: control, the host's channel,
 * then the console's output, whose out_rd moves as each byte goes. */
static void dcon_link_tx(void)
{
    volatile dcon_header_t *blk = dcon_link_blk;
    for (;;)
    {
        while (dcon_link_wire_at < dcon_link_wire_n)
        {
            if (!dcon_link_port->put(dcon_link_wire[dcon_link_wire_at]))
                return;
            dcon_link_wire_at++;
        }
        uint8_t ch, b;
        if (dcon_link_st_at < dcon_link_st_n)
        {
            ch = LINK_CH_CONTROL;
            b = (uint8_t)dcon_link_st[dcon_link_st_at++];
            if (dcon_link_st_at == dcon_link_st_n)
                dcon_link_st_n = dcon_link_st_at = 0;
        }
        else if (dcon_link_q_n)
        {
            ch = dcon_link_port->ch;
            b = dcon_link_q[dcon_link_q_tail];
            dcon_link_q_tail = (dcon_link_q_tail + 1) % DCON_LINK_QUEUE;
            dcon_link_q_n--;
        }
        else
        {
            const uint32_t rd = blk->out_rd;
            if (dcon_link_hold || rd == blk->out_wr)
                return;
            ch = LINK_CH_CONSOLE;
            b = dcon_link_out[rd];
            blk->out_rd = (rd + 1) % DCON_LINK_OUT;
        }
        dcon_link_wire_n = (uint8_t)link_enc_put(&dcon_link_enc, ch, b,
                                                 dcon_link_wire);
        dcon_link_wire_at = 0;
    }
}

void dcon_link_task(void)
{
    dcon_link_rx();
    dcon_link_status();
    dcon_link_tx();
}

void dcon_link_init(void *block, const dcon_link_port_t *port)
{
    dcon_link_port = port;
    dcon_init(block, true, dcon_link_task);
    dcon_link_blk = block;
    dcon_link_out = (volatile uint8_t *)block + DCON_HEADER_SIZE;
    dcon_link_in = dcon_link_out + DCON_LINK_OUT;
    /* A block kept from before the start keeps the tool's indices, which
     * dcon_init has left alone: one out of range starts over. */
    volatile dcon_header_t *blk = dcon_link_blk;
    if (blk->out_rd >= DCON_LINK_OUT)
        blk->out_rd = blk->out_wr;
    if (blk->in_wr >= DCON_LINK_IN)
        blk->in_wr = blk->in_rd;
    link_enc_init(&dcon_link_enc);
    link_dec_init(&dcon_link_dec);
    dcon_link_wire_n = dcon_link_wire_at = 0;
    dcon_link_st_n = dcon_link_st_at = 0;
    dcon_link_st_us = host_clock_us();
    dcon_link_st_ask = true;
    dcon_link_in_got = 0;
    dcon_link_hold = false;
    dcon_link_line_n = 0;
    dcon_link_line_over = false;
    dcon_link_q_tail = dcon_link_q_n = 0;
}

bool dcon_link_send(const char *buf, size_t len)
{
    if (len > DCON_LINK_QUEUE - dcon_link_q_n)
        return false;
    for (size_t i = 0; i < len; i++)
        dcon_link_q[(dcon_link_q_tail + dcon_link_q_n++) % DCON_LINK_QUEUE] =
            (uint8_t)buf[i];
    return true;
}

bool dcon_link_idle(void)
{
    return !dcon_link_q_n;
}
