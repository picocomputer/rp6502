/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "ddrcon.h"
#include "bridge.h"
#include "core/com/dcon.h"

#include <assert.h>

static_assert(DCON_SIZE <= DCON_MAX,
              "the debug console's rings fit the DDR3's window 6");

/* The tool reads the block itself, so the console is held to its pace, and
 * dcon has nothing to poll. */
void ddrcon_init(void)
{
    dcon_init(DCON_BLOCK, true, NULL);
}
