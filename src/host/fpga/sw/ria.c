/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "ria.h"
#include "mmio.h"
#include "core/api/api.h"
#include "core/com/com.h"
#include "core/com/manifold.h"
#include "core/com/rln.h"
#include "core/sys/ria.h"

#include <stdint.h>

void ria_trigger_sigint(void)
{
    REGS_IRQ_SET = RIA_IRQ_SIGINT;
}

void ria_op_done(void)
{
    REGS_IRQ_SET = RIA_IRQ_OP;
    api_set_regs_released();
}

bool ria_get_sigint(void)
{
    return (REGS_IRQ_SET & RIA_IRQ_SIGINT << 8) != 0;
}

void ria_uart_rx_offer(uint8_t ch)
{
    RX_OFFER = ch;
}

bool ria_uart_rx_reclaim(uint8_t *ch)
{
    uint32_t v = RX_RECLAIM;
    if (!(v & 0x100))
        return false;
    *ch = (uint8_t)v;
    return true;
}

int ria_uart_rx_peek(void)
{
    uint32_t v = RX_PEEK;
    return v & 0x100 ? (int)(v & 0xFF) : -1;
}

/* At most a FIFO's worth of bytes each pass, so a program that writes as
 * fast as the console takes it leaves the other tasks their turn. */
#define RIA_TASK_TX_MAX 16

void ria_task(void)
{
    /* The fabric's queue is the TX FIFO, 16 bytes as the Pico's is, so a
     * byte leaves it only when the console's output is empty, which it
     * becomes at the line's pace. While the line or a smooth scroll holds
     * the output, the queue fills and the fabric clears TX_READY, so the
     * 6502 waits too, as it does while the line editor's reply to a key
     * goes out whole. */
    for (unsigned n = 0; n < RIA_TASK_TX_MAX; n++)
    {
        uint32_t v;
        if (manifold_tx_len() || rln_replying() || !((v = UART_POP) & 0x100))
            break;
        manifold_putchar_raw((char)v);
    }

    /* A 6502 read of the UART that finds no byte sets a request, and a byte
     * is staged only then, so a console byte goes to the fabric only after
     * the 6502 has asked for one. Writing 0x200 clears the request when
     * nothing is queued, so a byte that arrives later waits for another such
     * read. */
    uint32_t st = RX_OFFER;
    if ((st & 3) == 3 && !com_rx_stage())
        RX_OFFER = 0x200;
}
