/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "link.h"
#include "link_apf.h"
#include "bridge.h"
#include "core/com/dcon.h"
#include "core/com/dcon_link.h"
#include "core/sys/sst.h"

#include <stdint.h>

/* The debug console's block. It is in no section the start clears, so a
 * start of the firmware finds the block it left, as dcon.h says. */
static uint32_t link_block[DCON_SIZE / 4] __attribute__((section(".noinit.link_block")));

#define LINK_SST(X) \
    X(SKIP, link_block, "the tool's, kept through a start")
SST_TABLE(link, LINK_SST)

static bool link_put(uint8_t b)
{
    if (!(LINK_TX & LINK_TX_ROOM))
        return false;
    LINK_TX = b;
    return true;
}

static int link_take(void)
{
    const uint32_t v = LINK_RX;
    return v & LINK_RX_VALID ? (int)(v & 0xFFu) : -1;
}

/* The firmware's own start, src/host/fpga/sw/crt0.S, which sets .data and
 * .bss up again and leaves .noinit. The soft CPU takes no interrupts, so
 * nothing runs before main sets the machine up again. */
void _start(void) __attribute__((noreturn));

static void link_reset(void)
{
    _start();
}

static const dcon_link_port_t link_port = {
    .put = link_put,
    .take = link_take,
    .ch = LINK_CH_APF,
    .rx = link_apf_rx,
    .reset = link_reset,
};

void link_init(void)
{
    dcon_link_init(link_block, &link_port);
}

void link_task(void)
{
    dcon_link_task();
    link_apf_task();
}
