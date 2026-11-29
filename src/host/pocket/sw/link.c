/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "link.h"
#include "link_frame.h"
#include "link_apf.h"
#include "bridge.h"
#include "core/com/manifold.h"
#include "core/sys/sst.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

static link_enc_t link_enc;
static link_dec_t link_dec;

/* The wire bytes received, taken from the port's small queue whenever the
 * firmware waits on the link, so what the computer types is not lost
 * while the console prints at the link's speed. The console reads them
 * from here, at its own pace, as it would from a UART. */
#define LINK_RX_RING 1024u
static uint8_t link_rx_ring[LINK_RX_RING];
static uint32_t link_rx_head, link_rx_tail;

/* A wake reconfigures the FPGA, so the link's queues start empty and its
 * framing starts over with them. */
#define LINK_SST(X)                                           \
    X(SKIP, link_enc, "starts over with the bitstream")       \
    X(SKIP, link_dec, "starts over with the bitstream")       \
    X(SKIP, link_rx_ring, "starts over with the bitstream")   \
    X(SKIP, link_rx_head, "starts over with the bitstream")   \
    X(SKIP, link_rx_tail, "starts over with the bitstream")
SST_TABLE(link, LINK_SST)

/* Moves what the port received into the ring. A byte that finds the ring
 * full is lost, as one that finds a UART's full is. */
static void link_rx_poll(void)
{
    uint32_t v;
    while ((v = LINK_RX) & LINK_RX_VALID)
        if (link_rx_head - link_rx_tail < LINK_RX_RING)
            link_rx_ring[link_rx_head++ % LINK_RX_RING] = (uint8_t)v;
}

/* Waits for room while the other end clocks the link; false when it does
 * not, and the byte is dropped. The port's received bytes are taken while
 * it waits. */
static bool link_put(uint8_t b)
{
    uint32_t st;
    link_rx_poll();
    while (!((st = LINK_TX) & LINK_TX_ROOM))
    {
        link_rx_poll();
        if (!(st & LINK_ACTIVE))
            return false;
    }
    LINK_TX = b;
    return true;
}

/* A frame cut short by a drop leaves the encoder to name its channel
 * again, which also ends a dangling escape at the decoder. */
void link_write(unsigned ch, const char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++)
    {
        uint8_t out[LINK_FRAME_MAX];
        size_t n = link_enc_put(&link_enc, (uint8_t)ch, (uint8_t)buf[i], out);
        for (size_t j = 0; j < n; j++)
            if (!link_put(out[j]))
            {
                link_enc_init(&link_enc);
                break;
            }
    }
}

void link_debugf(const char *fmt, ...)
{
    char buf[128];
    va_list va;
    va_start(va, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, va);
    va_end(va);
    if (n < 0)
        return;
    link_write(LINK_CH_DEBUG, buf,
               (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1);
}

static void link_wire_tx(const char *buf, int len)
{
    link_write(LINK_CH_CONSOLE, buf, (size_t)len);
}

/* Channel 0 is the console's and channel 2 the file monitor's,
 * link_apf.h. What arrives on another channel is dropped here; a
 * developer's patch for one problem takes it. */
static size_t link_wire_rx(char *buf, size_t max)
{
    size_t n = 0;
    link_rx_poll();
    while (n < max && link_rx_tail != link_rx_head)
    {
        uint8_t ch, b;
        if (!link_dec_take(&link_dec, link_rx_ring[link_rx_tail++ % LINK_RX_RING],
                           &ch, &b))
            continue;
        if (ch == LINK_CH_CONSOLE)
            buf[n++] = (char)b;
        else if (ch == LINK_CH_APF)
            link_apf_rx(b);
    }
    return n;
}

void link_init(void)
{
    link_enc_init(&link_enc);
    link_dec_init(&link_dec);
    link_rx_head = link_rx_tail = 0;
    manifold_set_wire(link_wire_tx, link_wire_rx, false);
}
