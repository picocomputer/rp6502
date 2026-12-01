/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "uart.h"
#include "bridge.h"
#include "core/com/manifold.h"

#include <stddef.h>
#include <stdint.h>

/* The console sends no faster than the line, so the core's queue fills
 * only by the line's own rounding, and a byte waits for room rather than
 * being lost. */
static void uart_tx(const char *buf, int len)
{
    for (int i = 0; i < len; i++)
    {
        while (!UART_TX)
            ;
        UART_TX = (uint8_t)buf[i];
    }
}

static size_t uart_rx(char *buf, size_t max)
{
    size_t n = 0;
    uint32_t v;
    while (n < max && ((v = UART_RX) & UART_RX_VALID))
        buf[n++] = (char)v;
    return n;
}

/* A person types on the line, so a Ctrl-C there raises the SIGINT. */
void uart_init(void)
{
    manifold_set_wire(uart_tx, uart_rx, false);
}
