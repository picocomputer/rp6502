/*
 * Copyright (c) 2026 Rumbledethumps
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * EXIT ($FF in RIA_OP) stops the 6502 before it runs another instruction, so
 * the store of '!' right after it in xreg.py's exitop ROM never happens.
 * The C runtimes count on this: neither spins after it.
 */

#include "mut.h"
#include "utest.h"

#include <string.h>

UTEST(exitop, exit_stops_the_6502_at_once)
{
    mut_console_start();
    ASSERT_TRUE(mut_boot(EXITOP_ROM));
    size_t len;
    const char *out = mut_console(&len);
    ASSERT_GE(len, (size_t)1);
    ASSERT_EQ(out[0], 'A');
    ASSERT_TRUE(memchr(out, '!', len) == NULL);
}

MUT_MAIN()
